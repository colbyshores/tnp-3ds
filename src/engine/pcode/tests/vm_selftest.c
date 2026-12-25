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
 *
 * Provenance: original.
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
#define F_ENTITY_RANGE "entity-index-out-of-range"
#define F_NAT_READONLY "natural-read-only"
#define F_LOCALS_OVERFLOW "locals-window-overflow"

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

/* I_DJNZ is [v_1 a_2]: the local-variable index first, offset last. */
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

/*
 * Routine entry header (PD-V17/V18, PINNED at PC_Interpret LAB_00458597): the two
 * bytes AT the code address a CALL targets are [0] = locals dwords to reserve and
 * [1] = count of args to move from the value stack into locals[0..n); the body
 * starts at address+2. Emit this immediately after asm_here() at every address a
 * test calls.
 */
static void asm_routine(Asm *a, unsigned localsReserve, unsigned argCount)
{
    asm_b(a, localsReserve);
    asm_b(a, argCount);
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

/*
 * The retail extract is a raw DWORD copy re-tagged by the opcode's own letter
 * (vm.c, PC_Interpret cases 0x23..0x36), so the observable result of a tag
 * mismatch is the stored BITS under the declared tag — not a converted value and
 * not a fault. Assert exactly that: the low 32 bits and the tag.
 */
static void expect_raw_top(PcodeVm *vm, uint32_t wantBits, uint8_t wantTag)
{
    uint32_t got;

    expect_sp(vm, 1);
    memcpy(&got, &vm->stack[0].v, sizeof got);
    CHECKF(vm->stack[0].tag == wantTag && got == wantBits,
           "expected raw 0x%08x under tag %u, got 0x%08x under tag %u",
           wantBits, wantTag, got, vm->stack[0].tag);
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
 * The counted loop as the RCC compiler emits it: the counter is LOCAL 1 (a decoy in
 * local 0 catches an ignored index), each pass adds 5 to the accumulator on the
 * stack, which DJNZ must leave alone.
 *
 *   push 77 ; DPLI 0      decoy
 *   push N  ; DPLI 1      counter
 *   push 0                accumulator
 * loop: push 5 ; ADD ; DJNZ 1 loop
 *   EXLI 0 ; EXLI 1 ; RET
 */
static void test_djnz_loop(int counter, int expectedSum, int expectedCounter)
{
    PcodeVm vm;
    Asm a;
    size_t loop, mark;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 77);      asm_b(&a, I_DPLI); asm_b(&a, 0);
    asm_push_int(&a, counter); asm_b(&a, I_DPLI); asm_b(&a, 1);
    asm_push_int(&a, 0);
    loop = asm_here(&a);
    asm_push_int(&a, 5);
    asm_b(&a, I_ADD);
    mark = asm_djnz(&a, 1);
    asm_link(&a, mark, 3, loop);
    asm_b(&a, I_EXLI); asm_b(&a, 0);
    asm_b(&a, I_EXLI); asm_b(&a, 1);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 3);
    expect_int_at(&vm, 0, expectedSum);
    expect_int_at(&vm, 1, 77);
    expect_int_at(&vm, 2, expectedCounter);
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
    /* Only opcodes that still fault this stage: I_SELF, the member/self (M/S)
     * variable ops (no selfEntity), I_CALLDAS, and I_RAND. I_CALLDAS (138) is
     * declared in rccobj.h but has NO case in PC_Interpret — 0x8a falls to the
     * interpreter's `default:` arm, which prints "PC_Parse: Unknown Code [138]"
     * and stops — so retail does not implement it either and the unimplemented
     * fault is the faithful behaviour. I_CALLAS now runs and is covered by
     * test_callas_alt_self below; I_JTAB runs and is covered by test_jtab below.
     * The direct/indirect calls
     * (I_CALL/I_CALLD) now run and are covered by test_call_* below; the G/L
     * variable ops that used to be here (I_EXGF, I_DPGI, I_DPLE, I_ALTLA, I_INCG,
     * I_DECL) run and are covered by test_var_* below; and the natural (N) ops
     * that used to be here (I_EXNI, I_ALTNA, ...) now run against nats[] and are
     * covered by test_var_natural below (PD-V12). */
    static const unsigned unimplemented[] = {
        I_SELF, I_EXMS, I_EXSE, I_DPSE,
        I_CALLDAS, I_RAND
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

static uint32_t rand_1000(void *user) { (void)user; return 1000u; }

/* I_RAND turns a float operand into an int as 0x43e510 does. A long of 64 bits hides the
 * difference to lrintf; the 3DS has one of 32. */
static void test_rand_operand(void)
{
    static const struct { float n; int want; } c[] = {
        { 6.5f, 4 }, { 7.5f, 0 }, { 4294967808.0f, 488 }, { 2147483648.0f, 1000 },
        { 1e20f, 0 }, { 0.4f, 0 }
    };
    PcodeVm vm;
    Asm a;
    size_t i;

    PcodePrims_SetRandProvider(rand_1000, NULL);
    for (i = 0; i < sizeof c / sizeof c[0]; i++) {
        asm_reset(&a);
        asm_b(&a, I_PUSHF);
        asm_f32(&a, c[i].n);
        asm_b(&a, I_RAND);
        asm_ret(&a);
        (void)run(&vm, &a, 0);
        CHECKF(vm.sp == 1 && vm.stack[0].tag == PCV_INT && vm.stack[0].v.i == c[i].want,
               "rand(%g) = %d", (double)c[i].n, vm.stack[0].v.i);
    }
    PcodePrims_SetRandProvider(NULL, NULL);
}

static void test_bounds_and_decode(void)
{
    PcodeVm vm;
    Asm a;
    size_t mark;
    int i;
    int rc;

    /* POP1 with nothing on the stack is not a fault in retail (it only moves the
     * pointer) and a shipped script relies on it; the values after it still pair up. */
    asm_reset(&a);
    asm_b(&a, I_POP1);
    asm_push_int(&a, 7);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    CHECKF(vm.sp == 1 && vm.stack[0].v.i == 7, "a push after an empty drop is kept");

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
    expect_clean(&vm, rc);          /* over-popping only empties the stack */
    CHECKF(vm.sp == 0, "POPD past the bottom leaves an empty stack");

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

    /* and where the original's cap is: 19999 instructions run, one more does not (jumps to the next one, then a RET) */
    {
        static uint8_t line[3 * 20000 + 2];
        int            n;

        asm_reset(&a);
        mark = asm_jump(&a, I_JMP);
        asm_link(&a, mark, 2, asm_here(&a));
        for (n = 19998; n <= 19999; n++) {
            for (i = 0; i < n; i++)
                memcpy(line + 3 * i, a.code, 3);
            line[3 * n] = I_RET;
            line[3 * n + 1] = 0;
            PcodeVm_Init(&vm);
            vm.maxSteps = PCVM_RETAIL_STEPS;
            rc = PcodeVm_Execute(&vm, line, (size_t)(3 * n + 2), 0);
            if (n == 19998)
                expect_clean(&vm, rc);
            else
                expect_fault(&vm, rc, F_STEPS);
        }
    }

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

    /* a type error: a code pointer is not ordered against zero */
    asm_reset(&a);
    asm_b(&a, I_PUSHC);
    asm_u32(&a, 4);
    mark = asm_jump(&a, I_JGTZ);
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
    CHECK(rc == 0 && vm.stack[0].v.i == 0, "two string indices compare raw, never dereferenced");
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

    /* Retail slots are untyped and zeroed: INC on an unwritten one gives 1. */
    asm_reset(&a);
    asm_var(&a, I_INCG, 7);
    asm_var(&a, I_EXGI, 7);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 1);
}

/*
 * PD-V13 SUPERSEDED. The old rule ("a slot stored as int and extracted as float
 * faults, no coercion") was the port inventing a check the engine does not have.
 * PC_Interpret cases 0x23..0x36 are one raw DWORD copy plus a tag taken from the
 * opcode's own type letter — I_EXLI (0x2d) `puVar12[sp] = DAT_006d4a68[v +
 * param_2]; goto LAB_00457e9d` (tag 1) and I_EXLF (0x2e) the identical copy
 * `goto LAB_004581dc` (tag 2) — and the engine's variable storage carries no tags
 * at all, so there is nothing to check against. The declared letter wins and the
 * bits move unchanged, which makes the result the stored bits REINTERPRETED, not
 * converted. On COMPANY this exact shape (an int-shaped dword read by I_EXLF)
 * accounted for 42 of the 156 type-errors the old rule produced, every one of
 * them ordinary compiled code rather than malformed bytecode.
 */
static void test_var_type_mismatch(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* stored int 5, extracted as float: the bits 0x00000005 under tag FLOAT */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_DPGI, 2);
    asm_var(&a, I_EXGF, 2);            /* declared float, stored int */
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_raw_top(&vm, 5u, (uint8_t)PCV_FLOAT);

    /* and the reverse: stored float 2.0f, extracted as int, is its bit pattern */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 2.0f);
    asm_var(&a, I_DPGF, 2);
    asm_var(&a, I_EXGI, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_raw_top(&vm, 0x40000000u, (uint8_t)PCV_INT);
}

/*
 * The relaxed deposit rule (PC_Interpret cases 0x3c..0x54): a deposit checks no
 * declared type either — only float<->int converts, everything else is the popped
 * DWORD stored under the declared tag. A string-declared slot is the one place the
 * port cannot copy retail verbatim: retail's string dword is an INDEX, so an
 * index-shaped payload keeps the index tag instead of being read back as a char*.
 */
static void test_var_deposit_coercion(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* PINNED (case 0x46): a float ROUNDS into an int slot, 2.7 -> 3. */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 2.7f);
    asm_var(&a, I_DPGI, 0);
    asm_var(&a, I_EXGI, 0);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 3);

    /* int 7 into a float slot: retail stores `(float)(int)`, so exactly 7.0f. */
    asm_reset(&a);
    asm_push_int(&a, 7);
    asm_var(&a, I_DPGF, 1);
    asm_var(&a, I_EXGF, 1);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 7.0f);

    /* int 7 into a STRING slot stays an index — never a fabricated char *. */
    asm_reset(&a);
    asm_push_int(&a, 7);
    asm_var(&a, I_DPGS, 2);
    asm_var(&a, I_EXGS, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 7u);

    /* int 5 into an ENTITY slot is an entity index. */
    asm_reset(&a);
    asm_push_int(&a, 5);
    asm_var(&a, I_DPGE, 3);
    asm_var(&a, I_EXGE, 3);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    CHECKF(vm.sp == 1 && vm.stack[0].tag == (uint8_t)PCV_ENTITY &&
           vm.stack[0].v.i == 5,
           "DPGE stored tag %d i=%d, expected entity index 5",
           vm.sp > 0 ? vm.stack[0].tag : -1, vm.sp > 0 ? vm.stack[0].v.i : -1);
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

/* ------------------------------------------------------------------------ */
/* 7b. natural (N) scope                                                     */
/*                                                                           */
/* PD-V12, pinned at PC_Interpret: N is the object's Nats table (DAT_0052e5f0 */
/* + 8 + n*0x10 -> var block, value at +0xc), a module-level namespace that   */
/* has nothing to do with a call frame. Routine arguments are LOCALS (see     */
/* test_call_args), so nothing here is call state.                            */
/* ------------------------------------------------------------------------ */

static int run_nats(PcodeVm *vm, const Asm *a, int natCount)
{
    int rc;

    PcodeVm_Init(vm);
    vm->natCount = natCount;
    rc = PcodeVm_Execute(vm, a->code, a->len, 0);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0), "return %d and vm->fault %d disagree",
           rc, vm->fault);
    return rc;
}

static void test_var_natural(void)
{
    PcodeVm vm;
    Asm a;
    int rc;

    /* DPNI / EXNI round trip, and N is its own namespace: the same index in N, G
     * and L holds three independent values. */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 42);
    asm_var(&a, I_DPNI, 3);
    asm_var(&a, I_EXNI, 3);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 42);
    CHECKF(vm.nats[3].value.tag == (uint8_t)PCV_INT && vm.nats[3].value.v.i == 42,
           "natural 3 is tag %d i=%d, expected int 42",
           vm.nats[3].value.tag, vm.nats[3].value.v.i);
    CHECKF(vm.globals[3].tag == (uint8_t)PCV_VOID &&
           vm.locals[3].tag == (uint8_t)PCV_VOID,
           "natural aliased global or local (g tag %d, l tag %d)",
           vm.globals[3].tag, vm.locals[3].tag);

    /* float natural round trip (DPNF / EXNF) */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 2.5f);
    asm_var(&a, I_DPNF, 1);
    asm_var(&a, I_EXNF, 1);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 2.5f);

    /* a string natural round-trips the unresolved index, as a string global does */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 9);
    asm_var(&a, I_DPNS, 2);
    asm_var(&a, I_EXNS, 2);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 9u);

    /* compound alter family: ALTNA add, ALTNS sub, ALTNM mul, ALTND div */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 10);
    asm_var(&a, I_DPNI, 0);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_ALTNA, 0);             /* 10 + 5 = 15 */
    asm_b(&a, I_PSHID); asm_u32(&a, 3);
    asm_var(&a, I_ALTNS, 0);             /* 15 - 3 = 12 */
    asm_b(&a, I_PSHID); asm_u32(&a, 2);
    asm_var(&a, I_ALTNM, 0);             /* 12 * 2 = 24 */
    asm_b(&a, I_PSHID); asm_u32(&a, 6);
    asm_var(&a, I_ALTND, 0);             /* 24 / 6 = 4.0 (DIV is always float) */
    asm_var(&a, I_EXNF, 0);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 4.0f);

    /* inc / dec on a natural */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 7);
    asm_var(&a, I_DPNI, 4);
    asm_var(&a, I_INCN, 4);              /* 8 */
    asm_var(&a, I_INCN, 4);              /* 9 */
    asm_var(&a, I_DECN, 4);              /* 8 */
    asm_var(&a, I_EXNI, 4);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 8);

    /* read-only natural: the deposit faults and stores nothing, and the value it
     * would have written stays on the stack (retail prints "Attempted write to
     * Read Only Natural %s" and keeps running; this port faults instead). */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 1);
    asm_var(&a, I_DPNI, 1);              /* first write: allowed */
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    CHECKF(vm.nats[1].value.v.i == 1, "first write to a natural was refused (i=%d)",
           vm.nats[1].value.v.i);

    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 99);
    asm_var(&a, I_DPNI, 1);              /* now read-only */
    asm_ret(&a);
    PcodeVm_Init(&vm);
    vm.nats[1].value.tag = (uint8_t)PCV_INT;
    vm.nats[1].value.v.i = 1;            /* as if written above */
    PcodeVm_SetNatReadOnly(&vm, 1, 1);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_fault(&vm, rc, F_NAT_READONLY);
    CHECKF(vm.sp == 1 && vm.stack[0].v.i == 99,
           "read-only deposit must not pop (sp=%d)", vm.sp);
    CHECKF(vm.nats[1].value.v.i == 1, "read-only deposit stored anyway (i=%d)",
           vm.nats[1].value.v.i);
    /* clearing the flag makes it writable again */
    PcodeVm_SetNatReadOnly(&vm, 1, 0);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    CHECKF(vm.nats[1].value.v.i == 99, "writable natural lost the write (i=%d)",
           vm.nats[1].value.v.i);

    /* DELIBERATE retail asymmetry: the read-only test lives only on the deposit
     * path in PC_Interpret (cases 0x3c..0x40). I_ALTNA (0x55) and I_INCN (0x61)
     * write the same var+0xc with no such test, so a read-only natural is still
     * alterable and incrementable there. The port mirrors that rather than tidying
     * it — see vm.c's vm_writable() and pcode-calling.md. */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 1);
    asm_var(&a, I_ALTNA, 2);             /* retail: no read-only test here */
    asm_var(&a, I_INCN, 2);              /* retail: nor here */
    asm_var(&a, I_EXNI, 2);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    vm.nats[2].value.tag = (uint8_t)PCV_INT;
    vm.nats[2].value.v.i = 5;
    PcodeVm_SetNatReadOnly(&vm, 2, 1);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 7);

    /* naturals follow the same raw-copy rule as globals and locals: stored int 5,
     * extracted as float, is the bits 0x00000005 under tag FLOAT, not a fault
     * (see test_var_type_mismatch for the decomp evidence). */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 5);
    asm_var(&a, I_DPNI, 0);
    asm_var(&a, I_EXNF, 0);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_raw_top(&vm, 5u, (uint8_t)PCV_FLOAT);

    /* underflow: a deposit with nothing to deposit faults and consumes nothing */
    asm_reset(&a);
    asm_var(&a, I_DPNI, 0);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);
    expect_sp(&vm, 0);

    /* an alter on an unwritten natural starts from 0, as for G/L */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 1);
    asm_var(&a, I_ALTNA, 6);
    asm_var(&a, I_EXNI, 6);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 1);

    /* bounds: with a declared Nats count the index must be inside it, and an
     * in-range-but-unwritten natural reads back a typed zero */
    asm_reset(&a);
    asm_var(&a, I_EXNI, 5);
    asm_ret(&a);
    rc = run_nats(&vm, &a, 2);
    expect_fault(&vm, rc, F_VAR_RANGE);

    asm_reset(&a);
    asm_var(&a, I_EXNI, 1);
    asm_ret(&a);
    rc = run_nats(&vm, &a, 2);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 0);
}

static void test_var_scope_faults(void)
{
    /* Member (M) and self (S) variable ops fault while no selfEntity is bound.
     * None may touch the stack or crash. The natural (N) ops that used to be in
     * this list now run — see test_var_natural (PD-V12). */
    static const unsigned faulting[] = {
        I_EXMI, I_EXMF, I_EXMS, I_EXME,   /* member extract */
        I_DPMI, I_DPMS,                    /* member deposit */
        I_EXSI, I_EXSF, I_EXSE,            /* self extract   */
        I_DPSI, I_DPSS, I_DPSE             /* self deposit   */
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
    asm_routine(&a, 4, 0);               /* header: 4 locals, 0 args */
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
    asm_routine(&a, 4, 0);               /* header: 4 locals, 0 args */
    asm_push_int(&a, 2);                 /* mid push 2 */
    call_leaf = asm_calld(&a);
    asm_push_int(&a, 3);                 /* mid resumes: push 3 */
    asm_ret(&a);                         /* back to caller */

    leaf = asm_here(&a);
    asm_routine(&a, 4, 0);               /* header: 4 locals, 0 args */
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

/* ------------------------------------------------------------------------ */
/* 8b. argument passing (PD-V18)                                             */
/*                                                                           */
/* PINNED at PC_Interpret's CALL epilogue (LAB_00458597): the caller pushes   */
/* the args then the code value, and the CALL itself copies the top argc      */
/* value-stack dwords into the callee's locals[0..argc) (deepest = locals[0]  */
/* = leftmost argument) and pops them. So arguments are LOCAL (L) scope — a   */
/* callee reads them with I_EXL*, never I_EXN* — and the value stack holds no */
/* arguments by the time the callee's first instruction runs. The earlier     */
/* "args stay on the value stack" reading (PD-V18 as first written) is wrong. */
/* ------------------------------------------------------------------------ */

/* routine add2(int a, int b) { return a + b; } driven through I_CALLD. */
static void test_call_args(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld, callee;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 7);                  /* arg0 — leftmost, pushed first */
    asm_push_int(&a, 35);                 /* arg1 */
    calld = asm_calld(&a);                /* header moves 2 args */
    asm_ret(&a);                          /* caller: result is on the stack */

    callee = asm_here(&a);
    asm_routine(&a, 4, 2);                /* 4 locals reserved, 2 args moved */
    asm_var(&a, I_EXLI, 0);               /* a */
    asm_var(&a, I_EXLI, 1);               /* b */
    asm_b(&a, I_ADD);
    asm_ret(&a);                          /* leaves the sum, returns to caller */
    asm_patch32(&a, calld, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 42);              /* only the result is left on the stack */
    /* The args landed in the callee's own window (entry frame window is
     * PC_LOCALS_PER_FRAME, so the callee's base is PC_LOCALS_PER_FRAME) in source
     * order: locals[0] = 7, locals[1] = 35. */
    CHECKF(vm.locals[PC_LOCALS_PER_FRAME].v.i == 7 &&
           vm.locals[PC_LOCALS_PER_FRAME + 1].v.i == 35,
           "args did not land in the callee's locals: %d, %d",
           vm.locals[PC_LOCALS_PER_FRAME].v.i,
           vm.locals[PC_LOCALS_PER_FRAME + 1].v.i);
    CHECKF(vm.locals[0].tag == (uint8_t)PCV_VOID &&
           vm.locals[1].tag == (uint8_t)PCV_VOID,
           "arg move wrote the caller's window (l0 tag %d, l1 tag %d)",
           vm.locals[0].tag, vm.locals[1].tag);
}

/* Mixed-type arguments keep their tags through the move, and the callee reads
 * each one with the matching I_EXL<type>. */
static void test_call_args_types(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld, callee;
    int rc;

    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 1.5f);/* arg0 float */
    asm_push_int(&a, 4);                  /* arg1 int */
    calld = asm_calld(&a);
    asm_ret(&a);

    callee = asm_here(&a);
    asm_routine(&a, 4, 2);
    asm_var(&a, I_EXLF, 0);               /* float arg */
    asm_var(&a, I_EXLI, 1);               /* int arg */
    asm_b(&a, I_ADD);                     /* values.c promotes to float: 5.5 */
    asm_ret(&a);
    asm_patch32(&a, calld, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 5.5f);
}

/* The same convention through the indirect I_CALL form: the code value is pushed
 * AFTER the args and is popped as the target, not moved as an argument. */
static void test_call_args_indirect(void)
{
    PcodeVm vm;
    Asm a;
    size_t pushc, callee;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 20);                 /* arg0 */
    asm_push_int(&a, 22);                 /* arg1 */
    pushc = asm_here(&a);
    asm_push_code(&a, 0);                 /* target (patched) — not an argument */
    asm_call(&a);
    asm_ret(&a);

    callee = asm_here(&a);
    asm_routine(&a, 4, 2);
    asm_var(&a, I_EXLI, 0);
    asm_var(&a, I_EXLI, 1);
    asm_b(&a, I_ADD);
    asm_ret(&a);
    asm_patch32(&a, pushc + 1, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 42);
}

/* Two levels, each with its own arguments: mid(a,b) returns a+b and passes the
 * sum plus a third value down to leaf(x,y) = x+y. Each frame's args land in its
 * own window and the caller's window is untouched. */
static void test_call_args_nested(void)
{
    PcodeVm vm;
    Asm a;
    size_t call_mid, call_leaf, mid, leaf;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 7);                  /* mid arg0 */
    asm_push_int(&a, 35);                 /* mid arg1 */
    call_mid = asm_calld(&a);
    asm_ret(&a);                          /* caller: leaf's result is on the stack */

    mid = asm_here(&a);
    asm_routine(&a, 4, 2);
    asm_var(&a, I_EXLI, 0);
    asm_var(&a, I_EXLI, 1);
    asm_b(&a, I_ADD);                     /* 42, left on the stack as leaf's arg0 */
    asm_push_int(&a, 100);                /* leaf arg1 */
    call_leaf = asm_calld(&a);
    asm_ret(&a);                          /* back to the caller with leaf's result */

    leaf = asm_here(&a);
    asm_routine(&a, 4, 2);
    asm_var(&a, I_EXLI, 0);
    asm_var(&a, I_EXLI, 1);
    asm_b(&a, I_ADD);                     /* 142 */
    asm_ret(&a);

    asm_patch32(&a, call_mid, (uint32_t)mid);
    asm_patch32(&a, call_leaf, (uint32_t)leaf);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 142);
    /* mid's args are in its window (base PC_LOCALS_PER_FRAME), leaf's in the next
     * window up (base 2*PC_LOCALS_PER_FRAME). */
    CHECKF(vm.locals[PC_LOCALS_PER_FRAME].v.i == 7,
           "mid arg0 clobbered: %d", vm.locals[PC_LOCALS_PER_FRAME].v.i);
    CHECKF(vm.locals[2 * PC_LOCALS_PER_FRAME].v.i == 42 &&
           vm.locals[2 * PC_LOCALS_PER_FRAME + 1].v.i == 100,
           "leaf args wrong: %d, %d",
           vm.locals[2 * PC_LOCALS_PER_FRAME].v.i,
           vm.locals[2 * PC_LOCALS_PER_FRAME + 1].v.i);
}

/* A routine that declares 0 args must not touch the value stack, and one called
 * with no args must not read any: argc 0 is the no-op case of the move. */
static void test_call_args_none(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld, callee;
    int rc;

    asm_reset(&a);
    asm_push_int(&a, 5);                  /* a value, not an argument */
    calld = asm_calld(&a);
    asm_ret(&a);

    callee = asm_here(&a);
    asm_routine(&a, 4, 0);                /* takes nothing */
    asm_push_int(&a, 6);
    asm_ret(&a);
    asm_patch32(&a, calld, (uint32_t)callee);

    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_sp(&vm, 2);                    /* the caller's 5 is still there */
    expect_int_at(&vm, 0, 5);
    expect_int_at(&vm, 1, 6);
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
    asm_routine(&a, 4, 0);               /* header: 4 locals, 0 args */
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
    asm_routine(&a, 4, 0);               /* header: 4 locals, 0 args */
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
 * value stack never grows, so the frame bound (not the stack bound) stops it.
 * The entry point is NOT a routine entry: PC_Interpret's prologue starts
 * executing at the address it is given and takes the locals base from its
 * caller, so only the CALLED routine carries an entry header. */
static void test_call_frame_overflow(void)
{
    PcodeVm vm;
    Asm a;
    size_t entry_call, self_call, routine;
    int rc;

    asm_reset(&a);
    entry_call = asm_calld(&a);          /* entry: CALLD routine */
    asm_ret(&a);
    routine = asm_here(&a);
    asm_routine(&a, 4, 0);               /* header: 4 locals, 0 args */
    self_call = asm_calld(&a);           /* routine: CALLD self */
    asm_ret(&a);
    asm_patch32(&a, entry_call, (uint32_t)routine);
    asm_patch32(&a, self_call, (uint32_t)routine);

    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_FRAME_OVERFLOW);
    CHECKF(vm.sp == 0,
           "frame overflow must not have grown the value stack (sp=%d)", vm.sp);
}

/* Three ways a routine's declared locals/args cannot be honoured, each faulting
 * WITHOUT consuming anything (the engine has no such checks — it trusts the
 * compiler and would run off its frame arena). */
static void test_call_locals_overflow(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld, callee;
    int rc;

    /* (a) the declared window does not fit locals[]: reserve 200 > PC_LOCALS_MAX */
    asm_reset(&a);
    calld = asm_calld(&a);
    asm_ret(&a);
    callee = asm_here(&a);
    asm_b(&a, 200); asm_b(&a, 0);        /* header: 200 locals, 0 args */
    asm_ret(&a);
    asm_patch32(&a, calld, (uint32_t)callee);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_LOCALS_OVERFLOW);
    CHECKF(vm.sp == 0, "locals overflow must leave the stack alone (sp=%d)", vm.sp);


    /* (b) argc > reserve: 2 args to move into a 1-slot window */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_push_int(&a, 2);
    calld = asm_calld(&a);
    asm_ret(&a);
    callee = asm_here(&a);
    asm_routine(&a, 1, 2);               /* 1 local, 2 args — cannot fit */
    asm_ret(&a);
    asm_patch32(&a, calld, (uint32_t)callee);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_LOCALS_OVERFLOW);
    CHECKF(vm.sp == 2, "arg move must not consume on a fault (sp=%d)", vm.sp);

    /* (c) fewer values on the stack than the header's arg count: underflow, and
     * the one value that IS there stays put */
    asm_reset(&a);
    asm_push_int(&a, 1);
    calld = asm_calld(&a);
    asm_ret(&a);
    callee = asm_here(&a);
    asm_routine(&a, 4, 3);               /* wants 3 args, only 1 is pushed */
    asm_ret(&a);
    asm_patch32(&a, calld, (uint32_t)callee);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNDER);
    CHECKF(vm.sp == 1 && vm.stack[0].v.i == 1,
           "arg underflow must leave the stack alone (sp=%d)", vm.sp);
}

/* A CALLD whose target has no room for its 2-byte entry header faults as an
 * out-of-range call target (the header read is part of validating the target). */
static void test_call_header_truncated(void)
{
    PcodeVm vm;
    Asm a;
    size_t calld;
    int rc;

    asm_reset(&a);
    calld = asm_calld(&a);               /* CALLD at 0, operand at 1..4 */
    asm_ret(&a);                          /* RET at 5, operand at 6 */
    asm_b(&a, 4);                         /* one header byte at 7 = len-1 */
    asm_patch32(&a, calld, 7u);           /* target = last byte: header truncated */

    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_CALL_TARGET_OOB);
    CHECKF(vm.sp == 0, "truncated header must leave the stack alone (sp=%d)", vm.sp);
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

/* Helpers defined further down this file, needed by the call/jump tests here. */
static int run_self_at(PcodeVm *vm, const Asm *a, void *pool, int index);
static void asm_self(Asm *a);

/* ------------------------------------------------------------------------ */
/* 8b. I_JTAB — the jump-table record walk (PC_Interpret case 0x79)          */
/* ------------------------------------------------------------------------ */

/*
 * Emit one comparison-kind JT record (PCODE_JT_EQB/EQW/EQD/NE/LT/GT/LE/GE). The
 * value width follows the kind exactly as Pcode_JumpTabRecordBytes() sizes it.
 * The 2-byte branch offset is emitted as zero and reported through `offAt` so the
 * caller can patch it once the target is known: the offset is relative to its OWN
 * field address (target = offsetField + int16), the convention both the decoder's
 * walk and the interpreter use.
 */
static void jt_rec(Asm *a, int kind, uint32_t value, size_t *offAt)
{
    asm_b(a, (unsigned)kind);
    switch (kind) {
    case PCODE_JT_EQB: asm_b(a, (unsigned)(value & 0xffu)); break;
    case PCODE_JT_EQW: asm_i16(a, (int)(int16_t)value);     break;
    default:           asm_u32(a, value);                   break;
    }
    *offAt = asm_here(a);
    asm_i16(a, 0);
}

static void jt_range(Asm *a, int32_t lo, int32_t hi, size_t *offAt)
{
    asm_b(a, PCODE_JT_RANGE);
    asm_u32(a, (uint32_t)lo);
    asm_u32(a, (uint32_t)hi);
    *offAt = asm_here(a);
    asm_i16(a, 0);
}

static void jt_link(Asm *a, size_t offAt, size_t target)
{
    asm_patch16(a, offAt, (int)(int16_t)((int64_t)target - (int64_t)offAt));
}

/*
 * A matching record branches to its target; a non-matching one resumes at the NEXT
 * RECORD, not past the table (`LAB_0045851b: puVar17 = puVar16; if (!bVar24)
 * <done>; goto LAB_004583ce;`), and JT_END ends the scan and resumes after itself.
 * The three paths are what the old "unimplemented" stub could not distinguish, so
 * each gets its own case here.
 */
static void test_jtab(void)
{
    PcodeVm vm;
    Asm     a;
    size_t  off;
    size_t  hit;
    size_t  fall;
    int     rc;

    /* (1) EQB match: selector 1 takes the first record. */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_JTAB);
    jt_rec(&a, PCODE_JT_EQB, 1u, &off);
    asm_b(&a, PCODE_JT_END);
    fall = asm_here(&a);
    asm_push_int(&a, 999);                       /* must NOT run */
    asm_ret(&a);
    hit = asm_here(&a);
    asm_push_int(&a, 111);
    asm_ret(&a);
    jt_link(&a, off, hit);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 111);
    (void)fall;

    /* (2) no match: the scan runs off the end and resumes after JT_END. */
    asm_reset(&a);
    asm_push_int(&a, 7);
    asm_b(&a, I_JTAB);
    jt_rec(&a, PCODE_JT_EQB, 1u, &off);
    jt_rec(&a, PCODE_JT_EQW, 2, &off);
    asm_b(&a, PCODE_JT_END);
    fall = asm_here(&a);
    asm_push_int(&a, 4);
    asm_ret(&a);
    jt_link(&a, off, asm_here(&a));              /* unreachable target, never taken */
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 4);
    CHECKF(asm_here(&a) > fall, "fall-through resume point is past the table");

    /* (3) the scan continues: the first record misses, the second hits. If the
     * not-taken path jumped past the whole table instead of to the next record,
     * this would land on the fall-through and push the wrong value. */
    asm_reset(&a);
    asm_push_int(&a, 2);
    asm_b(&a, I_JTAB);
    jt_rec(&a, PCODE_JT_EQD, 1u, &off);          /* miss */
    jt_link(&a, off, 0);                         /* patched below: never taken */
    jt_rec(&a, PCODE_JT_EQD, 2u, &off);          /* hit */
    asm_b(&a, PCODE_JT_END);
    fall = asm_here(&a);
    asm_push_int(&a, 5);
    asm_ret(&a);
    hit = asm_here(&a);
    asm_push_int(&a, 6);
    asm_ret(&a);
    jt_link(&a, off, hit);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 6);

    /* (4) the ordered kinds. LT is taken when selector < operand. */
    asm_reset(&a);
    asm_push_int(&a, 3);
    asm_b(&a, I_JTAB);
    jt_rec(&a, PCODE_JT_LT, 3u, &off);           /* 3 < 3 is false: must continue */
    jt_link(&a, off, 0);
    jt_rec(&a, PCODE_JT_LT, 4u, &off);           /* 3 < 4 is true: taken */
    asm_b(&a, PCODE_JT_END);
    fall = asm_here(&a);
    asm_push_int(&a, 7);
    asm_ret(&a);
    hit = asm_here(&a);
    asm_push_int(&a, 8);
    asm_ret(&a);
    jt_link(&a, off, hit);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 8);

    /* (5) JT_RANGE in range branches; out of range the scan moves to the next
     * record (`if ((int)v < lo || hi < (int)v) puVar16 = rec + 0xb;`). */
    asm_reset(&a);
    asm_push_int(&a, 5);
    asm_b(&a, I_JTAB);
    jt_range(&a, 10, 20, &off);                  /* 5 outside: continue */
    jt_link(&a, off, 0);
    jt_range(&a, 1, 9, &off);                    /* 5 inside: taken */
    asm_b(&a, PCODE_JT_END);
    fall = asm_here(&a);
    asm_push_int(&a, 9);
    asm_ret(&a);
    hit = asm_here(&a);
    asm_push_int(&a, 10);
    asm_ret(&a);
    jt_link(&a, off, hit);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 10);

    /* (6) a FLOAT selector is converted first — `if (tag == 2) { lVar27 =
     * CRT_FloatToInteger(); uVar15 = lVar27; }` — so 3.0 selects case 3. */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 3.0f);
    asm_b(&a, I_JTAB);
    jt_rec(&a, PCODE_JT_EQD, 3u, &off);
    asm_b(&a, PCODE_JT_END);
    fall = asm_here(&a);
    asm_push_int(&a, 11);
    asm_ret(&a);
    hit = asm_here(&a);
    asm_push_int(&a, 12);
    asm_ret(&a);
    jt_link(&a, off, hit);
    rc = run(&vm, &a, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 12);

    /* (7) a record whose target leaves the buffer faults, and consumes nothing
     * further: the selector was already popped, which is retail's behaviour. */
    asm_reset(&a);
    asm_push_int(&a, 1);
    asm_b(&a, I_JTAB);
    jt_rec(&a, PCODE_JT_EQB, 1u, &off);
    asm_b(&a, PCODE_JT_END);
    asm_push_int(&a, 13);
    asm_ret(&a);
    asm_patch16(&a, off, (int)(int16_t)32000);   /* far past the end of the code */
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_JUMP_OOB);
}

/*
 * JT_TABLE dispatches through an out-of-line body of i16 entries, each relative to
 * its OWN address, indexed by (selector - lo) from `tableAddr = rec + 9 + base`.
 * The body sits after the terminating JT_END, which is also what makes the
 * decoder's PD2 "the body cannot be inline" bound observable here: the scan's
 * not-taken path still resumes at rec + 11, so a table that fell through would
 * execute the body bytes as opcodes.
 */
static void test_jtab_table(void)
{
    PcodeVm vm;
    Asm     a;
    size_t  recAt;
    size_t  bodyAt;
    size_t  hit0;
    size_t  hit2;
    size_t  fall;
    int     rc;
    int     i;
    for (i = 0; i < 2; i++) {
        asm_reset(&a);
        asm_push_int(&a, i == 0 ? 0 : 2);        /* selector 0, then 2 */
        asm_b(&a, I_JTAB);
        recAt = asm_here(&a);
        asm_b(&a, PCODE_JT_TABLE);
        asm_u32(&a, 0u);                         /* lo */
        asm_u32(&a, 2u);                         /* hi */
        asm_i16(&a, 0);                          /* body base: patched below */
        asm_b(&a, PCODE_JT_END);
        fall = asm_here(&a);
        asm_push_int(&a, 11 + i);                /* fall-through, must not run */
        asm_ret(&a);
        hit0 = asm_here(&a);
        asm_push_int(&a, 21);
        asm_ret(&a);
        hit2 = asm_here(&a);
        asm_push_int(&a, 23);
        asm_ret(&a);

        /* The body is three i16 entries placed at the very end, self-relative. */
        bodyAt = asm_here(&a);
        asm_i16(&a, 0);                          /* entry 1 is never selected */
        asm_i16(&a, 0);
        asm_i16(&a, 0);
        /* base field: body = recAt + 9 + base */
        asm_patch16(&a, recAt + 9, (int)(int16_t)((int64_t)bodyAt - (int64_t)(recAt + 9)));
        /* entry i lives at bodyAt + 2*i and is relative to its own address */
        asm_patch16(&a, bodyAt + 0u, (int)(int16_t)((int64_t)hit0 - (int64_t)(bodyAt + 0u)));
        asm_patch16(&a, bodyAt + 4u, (int)(int16_t)((int64_t)hit2 - (int64_t)(bodyAt + 4u)));

        rc = run(&vm, &a, 0);
        expect_clean(&vm, rc);
        expect_int_top(&vm, i == 0 ? 21 : 23);
        CHECKF(asm_here(&a) > fall, "table body must sit past the fall-through");
    }
}

/*
 * I_CALLAS (case 0x89): rccobj.h writes it as `e c *`, so the entity INDEX is on
 * top and is popped first, then the code target, and both fall into the shared
 * CALL epilogue — which pushes the CALLER's self, sets the engine's self to the
 * popped index, and runs the callee under it; I_RET pops the saved self back. So
 * the alternate self is scoped to the callee frame, and the caller's self is
 * untouched.
 */
static void test_callas_alt_self(void)
{
    enum { SLOTS = 6, CALLER = 1, ALT = 4 };
    PcodeVm vm;
    Asm     a;
    size_t  pushc;
    size_t  callee;
    uint8_t pool[SLOTS * PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(pool, 0, sizeof pool);

    asm_reset(&a);
    pushc = asm_here(&a);
    asm_push_code(&a, 0);                /* PUSHC <callee>, patched below */
    asm_push_int(&a, ALT);               /* the alternate self index, on top */
    asm_b(&a, I_CALLAS);
    asm_self(&a);                        /* caller resumes: self must be CALLER */
    asm_ret(&a);
    callee = asm_here(&a);
    asm_routine(&a, 4, 0);
    asm_self(&a);                        /* callee sees ALT */
    asm_ret(&a);
    asm_patch32(&a, pushc + 1, (uint32_t)callee);

    rc = run_self_at(&vm, &a, pool, CALLER);
    expect_clean(&vm, rc);
    expect_sp(&vm, 2);                   /* [ALT (callee), CALLER (caller)] */
    /* I_SELF pushes an entity INDEX (tag PCV_ENTITY), not an int. */
    CHECKF(vm.stack[0].tag == (uint8_t)PCV_ENTITY && vm.stack[0].v.i == ALT,
           "callee self: tag %d i=%d, expected entity index %d",
           vm.stack[0].tag, vm.stack[0].v.i, ALT);
    CHECKF(vm.stack[1].tag == (uint8_t)PCV_ENTITY && vm.stack[1].v.i == CALLER,
           "caller self after RET: tag %d i=%d, expected entity index %d",
           vm.stack[1].tag, vm.stack[1].v.i, CALLER);
}

/* With no entity pool bound there is nothing to make the alternate self, so the
 * opcode faults the same way the M/S variable ops do. */
static void test_callas_needs_pool(void)
{
    PcodeVm vm;
    Asm     a;
    int     rc;

    asm_reset(&a);
    asm_push_code(&a, 9999u);
    asm_push_int(&a, 2);
    asm_b(&a, I_CALLAS);
    asm_ret(&a);
    rc = run(&vm, &a, 0);
    expect_fault(&vm, rc, F_UNIMPL);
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

/* Cases 0x76, 0x77 look at the bare dword: an actor is zero when it is actor 0. */
static void test_jump_on_actor(void)
{
    static uint8_t actor[PC_ENTITY_SIZE_BYTES];
    PcodeVm        vm;
    Asm            a;
    int            i;

    for (i = 0; i < 4; i++) {
        const int32_t slot = (i & 1) ? 3 : 0;
        const int     op = (i & 2) ? I_JNZ : I_JZ;
        size_t        mark, target;

        memset(actor, 0, sizeof actor);
        memcpy(actor + 4u * 0x51u, &slot, sizeof slot);     /* the weapon in hand */
        asm_reset(&a);
        asm_b(&a, I_EXSE);
        asm_b(&a, 0x51);
        mark = asm_jump(&a, op);
        asm_push_int(&a, 20);                               /* not taken */
        asm_ret(&a);
        target = asm_here(&a);
        asm_push_int(&a, 21);                               /* taken */
        asm_ret(&a);
        asm_link(&a, mark, 2, target);
        expect_clean(&vm, run_self(&vm, &a, actor));
        expect_int_top(&vm, (slot == 0) == (op == I_JZ) ? 21 : 20);
    }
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

/* Bind self by pool base + index (the engine's model) and run. */
static int run_self_at(PcodeVm *vm, const Asm *a, void *pool, int index)
{
    int rc;

    PcodeVm_Init(vm);
    PcodeVm_SetSelf(vm, pool, index);
    rc = PcodeVm_Execute(vm, a->code, a->len, 0);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0),
           "return %d and vm->fault %d disagree", rc, vm->fault);
    return rc;
}

/* Read a dword / float at slot `slot`, member `m` of a pool
 * (base + slot*444 + m*4) — the engine's DAT_005245d0 + (slot*0x6f + m)*4. */
static uint32_t pool_u32_at(const uint8_t *pool, int slot, unsigned m)
{
    const uint8_t *p = pool + (size_t)slot * PC_ENTITY_SIZE_BYTES + (size_t)m * 4u;

    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static float pool_f32_at(const uint8_t *pool, int slot, unsigned m)
{
    uint32_t bits = pool_u32_at(pool, slot, m);
    float    f;

    memcpy(&f, &bits, sizeof f);
    return f;
}

static void asm_self(Asm *a)
{
    asm_b(a, I_SELF);
}

/* I_SELF pushes the self entity INDEX as PCV_ENTITY (the engine's convention,
 * DAT_006d4a64). Via the SetSelfEntity compatibility shim the self index is 0. */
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
    CHECKF(vm.stack[0].v.i == 0,
           "I_SELF pushed index %d, expected 0 (single-entity self index)",
           vm.stack[0].v.i);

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
    CHECKF(entity_u32_at(ent, 3) == 10u, "DPMI stored %u, expected 10 (rounded)",
           entity_u32_at(ent, 3));

    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMI, 3);
    asm_ret(&a);
    rc = run_self(&vm, &a, ent);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 10);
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

/*
 * A resolved PCV_STRING is a char*, and a member slot is a raw DWORD — so what
 * goes into the slot cannot be the pointer. It is the string-table INDEX: retail
 * stores the popped DWORD verbatim for every tag (cases 0x4b/0x4d/0x4e/0x4f for
 * the M scope, 0x50/0x52/0x53/0x54 for the S scope) and a tag-3 DWORD in the
 * engine is read back as DAT_0052e5e4[idx], i.e. an index, never a char*. The
 * port resolved the index to text at push time (PD-V22), so DPMS recovers the
 * index by identity from the bound object's string table.
 *
 * The discriminator is the value: "hello" is string 0, so the correct store is
 * the dword 0, while storing the pointer's low 32 bits would leave a large
 * non-zero dword that names no string at all.
 */
static char g_ran[32];
static int  record_service(void *user, PcodeVm *vm, int self, const char *name)
{
    (void)user; (void)vm; (void)self;
    snprintf(g_ran, sizeof g_ran, "%s", name);
    return 1;
}

/* A service name that went through a string local arrives as an INDEX; retail runs it
 * just the same (the BAMC and MISSION vehicle drivers are made this way). */
static void test_run_service_takes_index(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    PcodeValue   arg[2], ret;

    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) return;
    PcodePrims_Reset();
    PcodePrims_Init();
    PcodePrims_SetServiceProvider(record_service, NULL);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    memset(arg, 0, sizeof arg);
    arg[0].tag = PCV_ENTITY;
    arg[1].tag = PCV_STRING_INDEX;                      /* index 0 */
    g_ran[0] = '\0';
    PcodePrim_Call(PcodePrims_FindByName("runService"), &vm, arg, 2, &ret);
    CHECKF(strcmp(g_ran, Object_String(o, 0)) == 0, "ran '%s'", g_ran);
    arg[1].v.i = 9999;
    g_ran[0] = '\0';
    PcodePrim_Call(PcodePrims_FindByName("runService"), &vm, arg, 2, &ret);
    CHECKF(g_ran[0] == '\0', "an index outside the table runs nothing");
    PcodePrims_SetServiceProvider(NULL, NULL);
    /* a service name kept in a local is still that name, not string 0 */
    {
        Asm a;
        int sv = (int)Object_StringCount(o);
        asm_reset(&a);
        asm_b(&a, I_PUSHS); asm_i16(&a, (int16_t)sv);
        asm_var(&a, I_DPLS, 0);
        asm_var(&a, I_EXLS, 0);
        asm_ret(&a);
        PcodeVm_Init(&vm);
        PcodeVm_BindObject(&vm, o);
        expect_clean(&vm, PcodeVm_Execute(&vm, a.code, a.len, 0));
        CHECKF(Object_String(o, sv) == NULL || vm.stack[0].v.i == sv,
               "service name index %d came back as %d", sv, vm.stack[0].v.i);
        CHECKF(Object_StringIdentity(o, Object_String(o, sv)) == (Object_String(o, sv) ? sv : -1),
               "identity of a service name");
    }
    Object_Free(o);
}

/* findActorNamed / findAllActorsNamed / countActorsNamed with a literal: the argument
 * arrives as resolved text and must match the INDEX actors carry at +0x1c. */
static void test_named_prims_take_literals(void)
{
    static uint8_t pool[4 * PC_ENTITY_SIZE_BYTES];
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    PcodeValue   arg, ret;
    uint32_t     live = 0x80000000u, name = 0u, other = 9u;
    int          i;

    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) return;
    PcodePrims_Reset();
    PcodePrims_Init();
    memset(pool, 0, sizeof pool);
    for (i = 0; i < 4; i++) {
        memcpy(pool + (size_t)i * PC_ENTITY_SIZE_BYTES + 0x11c, &live, 4);
        memcpy(pool + (size_t)i * PC_ENTITY_SIZE_BYTES + 0x1c, i >= 2 ? &name : &other, 4);
    }
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    vm.entityPoolBase = pool; vm.selfPoolCount = 4; vm.selfIndex = 0;
    memset(&arg, 0, sizeof arg);
    arg.tag = PCV_STRING; arg.v.s = Object_String(o, 0);
    CHECKF(PcodePrim_Call(PcodePrims_FindByName("findActorNamed"), &vm, &arg, 1, &ret) == 0 &&
           ret.tag == PCV_ENTITY && ret.v.i == 2, "findActorNamed(literal) = %d, want 2", ret.v.i);
    CHECKF(PcodePrim_Call(PcodePrims_FindByName("countActorsNamed"), &vm, &arg, 1, &ret) == 0 &&
           ret.v.i == 2, "countActorsNamed(literal) = %d, want 2", ret.v.i);
    vm.sp = 0;
    CHECKF(PcodePrim_MultiCall(PcodePrims_FindByName("findAllActorsNamed"), &vm, &arg, 1) == 0 &&
           vm.sp == 3 && vm.stack[2].v.i == 2, "findAllActorsNamed(literal) pushes 2 + count");
    arg.v.s = "not in the table";
    PcodePrim_Call(PcodePrims_FindByName("findActorNamed"), &vm, &arg, 1, &ret);
    CHECKF(ret.v.i == -1, "text outside the table matches nobody");
    Object_Free(o);
}

static void test_member_resolved_string_index(void)
{
    ObjBuf       b;
    size_t       len = build_vm_object(&b);
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    uint8_t      ent[PC_ENTITY_SIZE_BYTES];
    int          rc;

    memset(ent, 0, sizeof ent);
    ent[0] = 0x11;                         /* poison: a member-0 store must overwrite */
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "synthetic object must load");
    if (o == NULL) {
        return;
    }
    /* PUSHS 0 resolves to PCV_STRING "hello" (bound); DPMS stores its index. */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_self(&a);
    asm_var(&a, I_DPMS, 0);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    PcodeVm_SetSelfEntity(&vm, ent);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    CHECKF(entity_u32_at(ent, 0) == 0u,
           "DPMS stored 0x%08x, expected the string index 0 (a pointer low-dword "
           "would be non-zero)", entity_u32_at(ent, 0));

    /* And it reads back as an index, not as a reconstituted pointer: EXMS of the
     * same member yields PCV_STRING_INDEX 0, which is what a later compare or prim
     * call resolves against the object's table. */
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_self(&a);
    asm_var(&a, I_DPMS, 0);
    asm_self(&a);
    asm_var(&a, I_EXMS, 0);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    PcodeVm_SetSelfEntity(&vm, ent);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 0u);

    /* StockBackpack 0x34380 / BackpackPickup 0x33ea7: a string crosses a FLOAT member
     * through CVFI (0x457eb4 relabels a non-float) and comes back as the same string. */
    /* index 0 resolves to text when pushed; 1 is past the table and stays an index */
    for (int k = 0; k < 2; k++) {
        memset(ent, 0xaa, sizeof ent);
        asm_reset(&a);
        asm_b(&a, I_PUSHS); asm_i16(&a, (int16_t)k);
        asm_b(&a, I_CVFI);
        asm_self(&a);
        asm_var(&a, I_DPMF, 1);
        asm_self(&a);
        asm_var(&a, I_EXMF, 1);
        asm_b(&a, I_CVFI);
        asm_self(&a);
        asm_var(&a, I_DPMS, 2);
        asm_self(&a);
        asm_var(&a, I_EXMS, 2);
        asm_ret(&a);
        PcodeVm_Init(&vm);
        PcodeVm_BindObject(&vm, o);
        PcodeVm_SetSelfEntity(&vm, ent);
        rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
        expect_clean(&vm, rc);
        expect_string_index_top(&vm, (uint32_t)k);
    }

    Object_Free(o);
}

/*
 * A negative code target on I_CALLAS is a PRIM call, and retail's shared CALL
 * epilogue (LAB_00458597) overwrites the engine's self register before the native
 * call is made — so on the prim path the popped alternate self is simply discarded
 * and self is unchanged. The synthetic object registers "rand" as prim 1 with no
 * arguments; "sysprint" is prim 0 and takes one string, which is PUSHC -1 (the
 * port's prim encoding is -(index + 1)).
 */
static void test_callas_prim_discards_self(void)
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
    asm_reset(&a);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);          /* sysprint's string argument */
    asm_push_code(&a, 0xffffffffu);              /* prim 0 ("sysprint", 1 arg) */
    asm_push_int(&a, 3);                         /* alternate self: discarded */
    asm_b(&a, I_CALLAS);
    asm_self(&a);                                /* must still be the caller's 0 */
    asm_ret(&a);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    PcodeVm_SetSelfEntity(&vm, ent);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    CHECKF(vm.sp >= 1 && vm.stack[vm.sp - 1].tag == (uint8_t)PCV_ENTITY &&
           vm.stack[vm.sp - 1].v.i == 0,
           "I_CALLAS on a prim changed self: sp=%d top tag %d i=%d, expected index 0",
           vm.sp, vm.sp > 0 ? vm.stack[vm.sp - 1].tag : -1,
           vm.sp > 0 ? vm.stack[vm.sp - 1].v.i : -1);

    Object_Free(o);
}

/*
 * The string typed zero is a string-table INDEX, not a null char * (vm.c
 * pc_typed_zero). Retail has no null string: a tag-3 slot is a raw DWORD read as
 * DAT_0052e5e4[idx], so its zero image is index 0 — the same zero image the entity
 * case already models as entity index 0. A null char * was the wrong zero because
 * it is not a comparable string, and on COMPANY that single mismatch was the whole
 * residual type-error class: 8 actors, every one I_JNE (0x14) of an unwritten local
 * string slot against a literal, where retail compares two raw dwords and simply
 * finds them unequal and takes the branch.
 */
static void test_var_string_typed_zero(void)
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
    /* An unwritten string global reads back as index 0, not PCV_STRING/NULL. */
    asm_reset(&a);
    asm_var(&a, I_EXGS, 2);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    expect_string_index_top(&vm, 0u);

    /* And it compares as text: index 0 resolves to the object's string 0 ("hello"),
     * so I_TEQ against that literal is a clean TRUE rather than a type fault. */
    asm_reset(&a);
    asm_var(&a, I_EXGS, 2);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);          /* "hello" */
    asm_b(&a, I_TEQ);
    asm_ret(&a);
    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    rc = PcodeVm_Execute(&vm, a.code, a.len, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 1);

    Object_Free(o);
}

/*
 * The index convention (the engine's model). A synthetic entity at pool index 5:
 * I_SELF pushes 5, and both the self (S) and member (M) ops address
 * poolBase + 5*444 + m*4 — DAT_005245d0 + (5*0x6f + m)*4 in the engine.
 */
static void test_self_index_pool(void)
{
    enum { SLOTS = 6, SELF = 5 };
    PcodeVm vm;
    Asm     a;
    uint8_t pool[SLOTS * PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(pool, 0, sizeof pool);

    /* I_SELF pushes the self index (5), not a pointer. */
    asm_reset(&a);
    asm_self(&a);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    expect_sp(&vm, 1);
    CHECKF(vm.stack[0].tag == (uint8_t)PCV_ENTITY && vm.stack[0].v.i == SELF,
           "I_SELF pushed tag %d i=%d, expected entity index %d",
           vm.stack[0].tag, vm.stack[0].v.i, SELF);

    /* DPS writes through selfIndex (5): pool + 5*444 + m*4, not slot 0. */
    asm_reset(&a);
    asm_b(&a, I_PUSHF); asm_f32(&a, 3.5f);
    asm_var(&a, I_DPSF, 7);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    expect_sp(&vm, 0);
    CHECKF(pool_f32_at(pool, SELF, 7) == 3.5f,
           "DPSF stored at slot 5 member 7, got %g", (double)pool_f32_at(pool, SELF, 7));
    CHECKF(pool_f32_at(pool, 0, 7) == 0.0f, "DPSF must not touch slot 0");

    /* EXS reads it back through selfIndex. */
    asm_reset(&a);
    asm_var(&a, I_EXSF, 7);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    expect_float_top(&vm, 3.5f);

    /* DPM with I_SELF (pushes 5) writes through the popped index 5. */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 999u);
    asm_self(&a);
    asm_var(&a, I_DPMI, 9);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    CHECKF(pool_u32_at(pool, SELF, 9) == 999u,
           "DPMI via I_SELF stored at slot 5 member 9, got %u", pool_u32_at(pool, SELF, 9));

    /* EXM with I_SELF reads it back through the popped index 5. */
    asm_reset(&a);
    asm_self(&a);
    asm_var(&a, I_EXMI, 9);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 999);
}

/*
 * Cross-entity: the M ops address the index they POP, not the self index. Self is
 * slot 5, but the member op targets the index pushed below it (slot 2) — the case
 * the old single-entity port could not express.
 */
static void test_member_cross_entity_index(void)
{
    enum { SLOTS = 6, SELF = 5, OTHER = 2 };
    PcodeVm vm;
    Asm     a;
    uint8_t pool[SLOTS * PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(pool, 0, sizeof pool);

    /* value below, entity index on top (rccobj.h I_DPMI = `d e *[m_1]`). */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 4242u);
    asm_b(&a, I_PSHID); asm_u32(&a, (uint32_t)OTHER);
    asm_var(&a, I_DPMI, 4);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    CHECKF(pool_u32_at(pool, OTHER, 4) == 4242u,
           "DPMI addressed the popped index (slot 2), got %u", pool_u32_at(pool, OTHER, 4));
    CHECKF(pool_u32_at(pool, SELF, 4) == 0u,
           "DPMI must address the popped index, not self (slot 5 untouched)");

    /* EXMI with the popped index reads slot 2 back. */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, (uint32_t)OTHER);
    asm_var(&a, I_EXMI, 4);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, SELF);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 4242);
}

/*
 * An entity index outside the 512-slot pool CLAMPS to entity 0 (pinned retail
 * behaviour; scripts pass -1 sentinels and read a member anyway). A bad index at
 * bind time still unbinds, so I_SELF then faults as unimplemented.
 */
static void test_member_entity_index_range(void)
{
    enum { SLOTS = 6 };
    PcodeVm vm;
    Asm     a;
    uint8_t pool[SLOTS * PC_ENTITY_SIZE_BYTES];
    int     rc;

    memset(pool, 0, sizeof pool);

    /* popped index 512 (== PC_ENTITY_MAX_SLOTS) clamps to entity 0. */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 50u);
    asm_b(&a, I_PSHID); asm_u32(&a, 512u);
    asm_var(&a, I_DPMI, 0);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, 0);
    expect_clean(&vm, rc);
    {
        uint32_t stored;
        memcpy(&stored, pool, sizeof stored);
        CHECK(stored == 50u, "index 512 clamps to entity 0 for a deposit");
    }

    /* EXMI with a negative popped index (-1) clamps to entity 0 (reads 50). */
    asm_reset(&a);
    asm_b(&a, I_PSHID); asm_u32(&a, 0xFFFFFFFFu);
    asm_var(&a, I_EXMI, 0);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, 0);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 50);

    /* SetSelf with an out-of-range index unbinds: I_SELF then faults. */
    asm_reset(&a);
    asm_self(&a);
    asm_ret(&a);
    rc = run_self_at(&vm, &a, pool, 512);
    expect_fault(&vm, rc, F_UNIMPL);
}

/*
 * Regression (COMPANY stack-underflow): CALL/CALLD operands are object-BASE-relative
 * code addresses, but the VM runs the object's code region, which starts
 * OBJECT_HEADER_SIZE (0x14) past the object base. A routine call must read its
 * 2-byte entry header at code[target - 0x14], not code[target]. Before the fix the
 * VM indexed the raw object-relative address straight into object->code, reading
 * 0x14 bytes too far into the blob — a garbage [reserve][argc], and argc > sp meant
 * stack-underflow on almost every real service. This mirrors world.c exactly:
 * code = object->code, entry at codeAddr + 1, CALLD operand = object-relative
 * routine address. The other call tests use a raw Asm buffer (codeBase 0) and so
 * never exercised the object-relative base.
 */
static void test_call_object_relative_target(void)
{
    ObjBuf       b;
    Asm          a;
    PcodeObject *o = NULL;
    PcodeVm      vm;
    size_t       infoField, infoOffset, strHello;
    size_t       callerBody, calld, routine;
    int          rc;

    /* Assemble the code region as it will sit in the object, starting at the
     * object-relative code base (0x14). The caller is a service: a 1-byte locals
     * reserve header, then a body that pushes two args and CALLDs a routine. */
    asm_reset(&a);
    asm_b(&a, 0);                       /* service header: locals reserve 0 */
    callerBody = asm_here(&a);          /* body starts one past the header */
    asm_push_int(&a, 7);                /* arg0 */
    asm_push_int(&a, 35);               /* arg1 */
    calld = asm_calld(&a);              /* operand = routine address (patched) */
    asm_ret(&a);
    routine = asm_here(&a);
    asm_routine(&a, 4, 2);              /* reserve 4 dwords, move 2 args */
    asm_var(&a, I_EXLI, 0);
    asm_var(&a, I_EXLI, 1);
    asm_b(&a, I_ADD);                   /* 7 + 35 = 42 */
    asm_ret(&a);
    /* The CALLD operand is the routine's OBJECT-BASE-relative address: the code
     * base (0x14) plus its offset within the code region. */
    asm_patch32(&a, calld, (uint32_t)(OBJECT_HEADER_SIZE + routine));

    /* Lay the object: header, then the code region verbatim, then a string heap
     * (which bounds codeSize) and the info table. */
    memset(&b, 0, sizeof b);
    ob_str(&b, OBJECT_MAGIC);
    ob_u32(&b, 2u);
    ob_u32(&b, OBJECT_MINOR_PREFERRED);
    infoField = b.n;
    ob_u32(&b, 0u);
    memcpy(&b.d[b.n], a.code, a.len);   /* code region at object-relative 0x14 */
    b.n += a.len;
    strHello = b.n;
    ob_str(&b, "hello");
    infoOffset = b.n;
    ob_patch32(&b, infoField, (uint32_t)infoOffset);
    ob_u32(&b, 0u);                     /* services */
    ob_u32(&b, 0u);                     /* routines */
    ob_u32(&b, 0u);                     /* prims */
    ob_u32(&b, 0u);                     /* nats */
    ob_u32(&b, OBJECT_ENTITY_SIZE_ENGINE);
    ob_u32(&b, 0u);                     /* globals */
    ob_u32(&b, 1u);                     /* strings */
    ob_u32(&b, (uint32_t)strHello);

    CHECKF(Object_Load(b.d, b.n, &o, NULL) == OBJECT_OK, "call-object must load");
    if (o == NULL) {
        return;
    }
    /* The code region must start at blob + 0x14 — that is what makes codeBase
     * non-zero and the object-relative CALL operand meaningful. */
    CHECKF(o->code == o->blob + OBJECT_HEADER_SIZE,
           "object code must start at blob+0x14");

    PcodeVm_Init(&vm);
    PcodeVm_BindObject(&vm, o);
    /* Enter the service body exactly as world.c does: code = object->code, entryPc
     * = (codeAddr + 1) - 0x14 = callerBody. */
    rc = PcodeVm_Execute(&vm, o->code, o->codeSize, callerBody);
    expect_clean(&vm, rc);
    expect_int_top(&vm, 42);

    Object_Free(o);
}

/* ------------------------------------------------------------------------ */
/* 9b. multi-value prim dispatch through PcodeVm_Execute (PD-V21 multi path)  */
/*                                                                            */
/* A synthetic object whose Prims table names the two multi-value prims, so a */
/* CALL with a negative code value reaches vm_call_prim's multi branch and the */
/* prim pushes its OWN results through PcodeVm_Push (the dispatcher pushes no */
/* *ret). This proves the multi-value dispatch is live, not a dead API.        */
/* ------------------------------------------------------------------------ */

/*
 * Prims (identity = 0xffff - i, arity = aux):
 *   0 "keyNormalFor"     0xffff arity 1  -> code value -1
 *   1 "manyKeyValuesFor" 0xfffe arity 2  -> code value -2
 * String 0 = "match" (the manyKeyValuesFor key, resolved to PCV_STRING by PUSHS).
 */
static size_t build_multi_object(ObjBuf *b)
{
    size_t   infoField;
    uint32_t strMatch;
    uint32_t infoOffset;
    int      i;

    memset(b, 0, sizeof *b);
    ob_str(b, OBJECT_MAGIC);
    ob_u32(b, 2u);
    ob_u32(b, OBJECT_MINOR_PREFERRED);
    infoField = b->n;
    ob_u32(b, 0u);
    for (i = 0; i < 16; i++) {
        ob_u8(b, 0x90u);
    }
    strMatch = (uint32_t)b->n;
    ob_str(b, "match");

    infoOffset = (uint32_t)b->n;
    ob_patch32(b, infoField, infoOffset);
    ob_u32(b, 0u);                                 /* services */
    ob_u32(b, 0u);                                 /* routines */
    ob_u32(b, 2u);                                 /* prims */
    ob_str(b, "keyNormalFor");     ob_u16(b, 0xffffu); ob_u8(b, 1u);
    ob_str(b, "manyKeyValuesFor"); ob_u16(b, 0xfffeu); ob_u8(b, 2u);
    ob_u32(b, 0u);                                 /* nats */
    ob_u32(b, OBJECT_ENTITY_SIZE_ENGINE);          /* entsize 444 */
    ob_u32(b, 0u);                                 /* globals */
    ob_u32(b, 1u);                                 /* strings */
    ob_u32(b, strMatch);                           /* string 0 -> "match" */
    return b->n;
}

/* Providers keyed on world-actor index 7 (the entity's +0x134 value). */
static int   g_multi_norm_present;
static float g_multi_norm[3];

static int multi_norm_provider(void *user, int kvIndex, const char *key, float out[3])
{
    (void)user;
    if (kvIndex == 7 && key != NULL && strcmp(key, "normal") == 0 && g_multi_norm_present) {
        out[0] = g_multi_norm[0];
        out[1] = g_multi_norm[1];
        out[2] = g_multi_norm[2];
        return 1;
    }
    return 0;
}

static int   g_multi_find_count;
static float g_multi_find[4];

static int multi_find_provider(void *user, int kvIndex, const char *key,
                               float *out, int maxOut, int *outCount)
{
    int n, i;

    (void)user;
    *outCount = 0;
    if (kvIndex != 7 || key == NULL || strcmp(key, "match") != 0) {
        return 0;
    }
    n = g_multi_find_count;
    if (n > maxOut) {
        n = maxOut;
    }
    for (i = 0; i < n; i++) {
        out[i] = g_multi_find[i];
    }
    *outCount = n;
    return 0;
}

/* Init + bind + bind-self-pool + run, with run_bound's sp / fault checks. */
static int run_bound_pool(PcodeVm *vm, const Asm *a, const PcodeObject *o,
                          void *pool)
{
    int rc;

    PcodeVm_Init(vm);
    PcodeVm_BindObject(vm, o);
    PcodeVm_SetSelf(vm, pool, 0);
    rc = PcodeVm_Execute(vm, a->code, a->len, 0);
    CHECKF(vm->sp >= 0 && vm->sp <= PC_STACK_MAX, "sp %d outside 0..%d",
           vm->sp, PC_STACK_MAX);
    CHECKF((rc == 0) == (vm->fault == 0),
           "return %d and vm->fault %d disagree", rc, vm->fault);
    return rc;
}

static void test_bind_multi_prims(void)
{
    ObjBuf       b;
    size_t       len;
    PcodeObject *o = NULL;
    PcodeVm      vm;
    Asm          a;
    uint8_t      pool[2 * PC_ENTITY_SIZE_BYTES];
    int          rc;

    PcodePrims_Init();
    len = build_multi_object(&b);
    CHECKF(Object_Load(b.d, len, &o, NULL) == OBJECT_OK, "multi object must load");
    if (o == NULL) {
        return;
    }

    memset(pool, 0, sizeof pool);
    pool[0x134] = 7;                 /* entity 0 world-actor KV index = 7 */

    /* --- keyNormalFor(0), present: 10,20,30 -> pushed reversed (30,20,10). --- */
    g_multi_norm_present = 1;
    g_multi_norm[0] = 10.0f; g_multi_norm[1] = 20.0f; g_multi_norm[2] = 30.0f;
    PcodePrims_SetKvNormalProvider(multi_norm_provider, NULL);
    asm_reset(&a);
    asm_push_int(&a, 0);                         /* arg0 = entity index 0 */
    asm_push_code(&a, 0xffffffffu);              /* code -1 -> keyNormalFor */
    asm_call(&a);
    asm_ret(&a);
    rc = run_bound_pool(&vm, &a, o, pool);
    expect_clean(&vm, rc);
    CHECKF(vm.sp == 3, "keyNormalFor via Execute pushes 3 floats (sp=%d)", vm.sp);
    CHECKF(vm.stack[0].tag == (uint8_t)PCV_FLOAT && vm.stack[0].v.f == 30.0f,
           "knf[0]=30 (3rd), got tag %d f=%g", vm.stack[0].tag,
           (double)vm.stack[0].v.f);
    CHECKF(vm.stack[1].v.f == 20.0f, "knf[1]=20 (2nd)");
    CHECKF(vm.stack[2].v.f == 10.0f, "knf[2]=10 (1st, top)");

    /* --- keyNormalFor(0), absent -> 0,0,1. --- */
    g_multi_norm_present = 0;
    asm_reset(&a);
    asm_push_int(&a, 0);
    asm_push_code(&a, 0xffffffffu);
    asm_call(&a);
    asm_ret(&a);
    rc = run_bound_pool(&vm, &a, o, pool);
    expect_clean(&vm, rc);
    CHECKF(vm.sp == 3 && vm.stack[0].v.f == 0.0f && vm.stack[1].v.f == 0.0f &&
           vm.stack[2].v.f == 1.0f, "keyNormalFor absent via Execute -> 0,0,1");
    PcodePrims_SetKvNormalProvider(NULL, NULL);

    /* --- manyKeyValuesFor(0,"match"), 3 matches -> 3 floats + count int 3. --- */
    g_multi_find_count = 3;
    g_multi_find[0] = 1.5f; g_multi_find[1] = 2.5f; g_multi_find[2] = 3.5f;
    PcodePrims_SetKvFindProvider(multi_find_provider, NULL);
    asm_reset(&a);
    asm_push_int(&a, 0);                         /* arg0 = entity index (deepest) */
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);          /* arg1 = "match" (top) */
    asm_push_code(&a, 0xfffffffeu);              /* code -2 -> manyKeyValuesFor */
    asm_call(&a);
    asm_ret(&a);
    rc = run_bound_pool(&vm, &a, o, pool);
    expect_clean(&vm, rc);
    CHECKF(vm.sp == 4, "manyKeyValuesFor via Execute pushes 4 slots (sp=%d)", vm.sp);
    CHECKF(vm.stack[0].tag == (uint8_t)PCV_FLOAT && vm.stack[0].v.f == 1.5f,
           "mkvf[0]=1.5");
    CHECKF(vm.stack[1].v.f == 2.5f, "mkvf[1]=2.5");
    CHECKF(vm.stack[2].v.f == 3.5f, "mkvf[2]=3.5");
    CHECKF(vm.stack[3].tag == (uint8_t)PCV_INT && vm.stack[3].v.i == 3,
           "mkvf[3]=count int 3");

    /* --- manyKeyValuesFor(0,"match"), zero matches -> count int 0 only. --- */
    g_multi_find_count = 0;
    asm_reset(&a);
    asm_push_int(&a, 0);
    asm_b(&a, I_PUSHS); asm_i16(&a, 0);
    asm_push_code(&a, 0xfffffffeu);
    asm_call(&a);
    asm_ret(&a);
    rc = run_bound_pool(&vm, &a, o, pool);
    expect_clean(&vm, rc);
    CHECKF(vm.sp == 1 && vm.stack[0].tag == (uint8_t)PCV_INT && vm.stack[0].v.i == 0,
           "manyKeyValuesFor 0 matches via Execute -> count 0");
    PcodePrims_SetKvFindProvider(NULL, NULL);

    Object_Free(o);
}

int main(void)
{
    test_init();
    test_jump_on_actor();
    test_push_forms();
    test_string_index_fault();
    test_value_ops();
    test_stack_ops();
    test_jumps();
    test_djnz_loop(3, 15, 0);          /* three passes of +5 */
    test_djnz_loop(1, 5, 0);           /* one pass */
    test_djnz_loop(6, 30, 0);          /* six passes */
    test_djnz_loop(0, 5, -1);       /* zero counter: one pass, then falls through */
    test_stops();
    test_unimplemented();
    test_rand_operand();
    test_bounds_and_decode();
    test_var_global();
    test_var_local();
    test_var_uninitialised();
    test_var_type_mismatch();
    test_var_deposit_coercion();
    test_var_string_roundtrip();
    test_var_bounds();
    test_var_natural();
    test_var_scope_faults();
    test_call_nested();
    test_call_nested2();
    test_call_args();
    test_call_args_types();
    test_call_args_indirect();
    test_call_args_nested();
    test_call_args_none();
    test_call_indirect();
    test_call_locals_isolation();
    test_call_frame_overflow();
    test_call_locals_overflow();
    test_call_header_truncated();
    test_call_target_oob();
    test_call_indirect_type();
    test_jtab();
    test_jtab_table();
    test_callas_alt_self();
    test_callas_needs_pool();
    test_call_object_relative_target();
    test_bind_string_resolution();
    test_bind_prim_call();
    test_bind_prim_return_value();
    test_bind_prim_unregistered();
    test_bind_prim_arg_underflow();
    test_bind_multi_prims();
    test_self_pushes_entity();
    test_member_float_roundtrip();
    test_member_int_roundtrip();
    test_member_f_int_coercion();
    test_member_i_float_coercion();
    test_member_string_index();
    test_self_scope_roundtrip();
    test_member_range_fault();
    test_member_deposit_underflow();
    test_member_resolved_string_index();
    test_named_prims_take_literals();
    test_run_service_takes_index();
    test_callas_prim_discards_self();
    test_var_string_typed_zero();
    test_self_index_pool();
    test_member_cross_entity_index();
    test_member_entity_index_range();

    printf("pcode vm: %d checks, %d failures\n", checks, failures);
    if (failures != 0) {
        printf("VM SELFTEST FAILED\n");
        return 1;
    }
    printf("VM SELFTEST PASS\n");
    return 0;
}
