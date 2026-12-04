/*
 * vm.h — shared value/runtime types for the pcode interpreter (coordinator-provided).
 *
 * The VM is the stack machine PC_Interpret (FUN_00455a40) runs:
 *   - a value stack (global DAT_006d4924; stack pointer index 0x100),
 *   - per-slot type tags (+0x80 from the stack, tags 1=int 2=float 3=string 4=code),
 *   - an exec/locals frame (DAT_006d4a68).
 *
 * This header is the seam between two modules:
 *   values.c  — pure typed-value semantics (arith / compare / convert), no VM state.
 *   vm.c      — the fetch/decode/dispatch loop over the value stack.
 *
 * Types are shared; each module implements only its own functions.
 */
#ifndef TNP_PCODE_VM_H
#define TNP_PCODE_VM_H

#include <stdint.h>
#include "opcodes.h"  /* PcodeOpcode, Pcode_DecodeOne, PcodeInstr */

/* Value stack depth: the engine's SP is index 0x100. */
#define PC_STACK_MAX 256
/* Variable storage (object Globals table + per-call locals). */
#define PC_GLOBALS_MAX 256
#define PC_LOCALS_MAX   64

/* Tags match the engine's per-slot tags (rcc-pcode.md, loader-validation §6.1). */
typedef enum {
    PCV_VOID   = 0,
    PCV_INT    = 1,
    PCV_FLOAT  = 2,
    PCV_STRING = 3,
    PCV_CODE   = 4,
    PCV_ENTITY = 5,
    /* INTERNAL: a raw string-table INDEX pushed by I_PUSHS, not yet resolved to a
     * char*. Treating it as PCV_STRING would strcmp() the integer (a crash). The
     * string-resolution stage converts index -> PCV_STRING (v.s) later. */
    PCV_STRING_INDEX = 6
} PcodeValueType;

typedef struct {
    uint8_t tag;                 /* PcodeValueType */
    union {
        int32_t     i;
        float       f;
        const char *s;
        uint32_t    code;        /* bytecode offset */
    } v;
} PcodeValue;

/* ---- values.c — typed-value semantics (no VM state) ------------------- *
 * Each returns 0 on success, nonzero on a type error.
 * `op` is a PCODE_OPCODE_* value (add/sub/.. /teq../cvif/cvfi). */
int Pcode_ValueArith   (int op, PcodeValue a, PcodeValue b, PcodeValue *out);
int Pcode_ValueCompare (int op, PcodeValue a, PcodeValue b, int *outBool);
int Pcode_ValueConvert (int op, PcodeValue in, PcodeValue *out);

/* ---- vm.c — execution state + loop ------------------------------------ */
typedef struct {
    PcodeValue stack[PC_STACK_MAX];
    int        sp;               /* number of live slots (0..PC_STACK_MAX) */
    int        fault;            /* set on stack under/overflow or bad op */
    /* Variable access (G/L scopes). Indices in the bytecode are the slot index. */
    PcodeValue globals[PC_GLOBALS_MAX];
    int        globalCount;      /* set from the object Globals table when known */
    PcodeValue locals[PC_LOCALS_MAX];
    int        localCount;
    /* self/entity context: NULL until the entity system is wired; member (M) and
     * self (S) variable ops and I_SELF FAULT while this is NULL. */
    void      *selfEntity;
} PcodeVm;

void PcodeVm_Init(PcodeVm *vm);

/* Run bytecode `code[0..len)` starting at `entryPc` until I_RET/I_END, the
 * step cap, or a fault. Returns 0 on clean stop, nonzero on fault/truncation.
 * Branch targets resolve as: target = address-of-offset-field + int16 (the
 * decoder's convention). Implements the stack/arith/compare/jump/convert
 * opcodes; variable access, calls and prims are out of scope for this stage
 * (a fault of PCV_* unimplemented opcode). */
int PcodeVm_Execute(PcodeVm *vm, const uint8_t *code, size_t len, size_t entryPc);

#endif /* TNP_PCODE_VM_H */
