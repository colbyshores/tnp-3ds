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
#include "object.h"   /* PcodeObject — the bound .RPC object (strings + prims) */

/* Value stack depth: the engine's SP is index 0x100. */
#define PC_STACK_MAX 256
/* Variable storage (object Globals table + per-call locals). */
#define PC_GLOBALS_MAX 256
#define PC_LOCALS_MAX   64

/*
 * The engine's Entity is 444 bytes (0x1bc) — OBJECT_ENTITY_SIZE_ENGINE. A member
 * operand (the `m` in I_EXM<type>/I_DPM<type>) is a raw DWORD index into it, so
 * the byte offset of member m is 4*m and the valid member indices are
 * 0..PC_ENTITY_MEMBER_COUNT-1 (0..110). PINNED at PC_Interpret (FUN_00455a40)
 * cases 0x32..0x36 / 0x4b..0x4f: DAT_005245d0 + (entity*0x6f + member)*4, with
 * 0x6f*4 = 444 = the stride. See research/notes/analysis/entity-members.md.
 */
#define PC_ENTITY_SIZE_BYTES   444
#define PC_ENTITY_MEMBER_COUNT (PC_ENTITY_SIZE_BYTES / 4)   /* 111 */

/* Call / exec frames (rcc-pcode.md "Routine frame"; doc/rccobj.txt:40-48).
 * Each call owns its own window of PC_LOCALS_PER_FRAME slots inside the shared
 * locals[] array: the frame at depth d owns
 * locals[d*PC_LOCALS_PER_FRAME .. d*PC_LOCALS_PER_FRAME + PC_LOCALS_PER_FRAME).
 * The entry frame is depth 0 (base 0), so a local slot index is always relative
 * to the current frame's window base. PC_FRAME_MAX * PC_LOCALS_PER_FRAME tiles
 * PC_LOCALS_MAX exactly, so disjoint frames cannot overlap. */
#define PC_FRAME_MAX          16
#define PC_LOCALS_PER_FRAME    4   /* PC_LOCALS_MAX / PC_FRAME_MAX */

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

/*
 * One saved exec frame. A CALL stores the caller's resume state here so I_RET
 * can restore it; the callee then runs in the next locals window. `selfEntity`
 * is the frame's self / alternate-self slot — always NULL this stage because the
 * entity system is not wired (I_CALLAS/I_CALLDAS fault), but the slot exists so
 * the alternate-self stage has somewhere to put it without another layout change.
 */
typedef struct {
    size_t   returnPc;        /* pc to resume in the caller (just past the CALL) */
    int      savedLocalCount; /* caller's localCount, restored on I_RET          */
    int      localsBase;      /* caller's locals[] window base, restored on I_RET */
    void    *selfEntity;      /* frame self / alternate-self (NULL this stage)   */
} PcodeFrame;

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
    /* self/entity context: NULL until an entity is bound with
     * PcodeVm_SetSelfEntity. When NULL, I_SELF and the member (M) / self (S)
     * variable ops FAULT; when set it points at a PC_ENTITY_SIZE_BYTES (444) byte
     * entity buffer that I_SELF pushes and the M/S ops read/write at +4*member.
     * BORROWED (caller-owned, must outlive the VM). */
    void      *selfEntity;
    /* Call / exec frames. frameDepth counts the active frames INCLUDING the entry
     * frame (PcodeVm_Execute sets it to 1 on entry); localsBase is the current
     * frame's base offset into locals[]. frames[d] holds the caller state that
     * returning from frame d restores. Bounded by PC_FRAME_MAX: a deeper call
     * faults rather than overflowing. */
    PcodeFrame frames[PC_FRAME_MAX];
    int        frameDepth;
    int        localsBase;
    /* Bound .RPC object (NULL until PcodeVm_BindObject). When set, I_PUSHS
     * resolves its string index against the object's string table (Object_String)
     * and pushes a real PCV_STRING, and a CALL whose target is a negative code
     * value (a native/prim identity) dispatches through the PcodePrims registry.
     * BORROWED, exactly like the object's own pointers: the blob and the parsed
     * PcodeObject must outlive the VM. NULL keeps the pre-binding behaviour
     * (PUSHS pushes the raw index; prim calls fault unresolved). */
    const PcodeObject *object;
} PcodeVm;

void PcodeVm_Init(PcodeVm *vm);

/*
 * Bind a loaded .RPC object to the VM so it can resolve strings and call host
 * prims. Stores `obj` (may be NULL to unbind) and sets globalCount from the
 * object's Globals count, clamped to PC_GLOBALS_MAX (a one-byte variable operand
 * can never exceed that bound anyway, so the clamp only keeps the value honest).
 * The prim registry itself is process-global (PcodePrims_*); binding the object is
 * what lets a CALL map a negative code value to a Prims-table entry (name + arity)
 * and then to a registered host function. The object is BORROWED and must outlive
 * the VM. NULL vm is a no-op.
 */
void PcodeVm_BindObject(PcodeVm *vm, const PcodeObject *obj);

/*
 * Bind `entity` — a caller-owned buffer of at least PC_ENTITY_SIZE_BYTES (444)
 * bytes — as the VM's self entity. I_SELF pushes it as a PCV_ENTITY and the
 * member (M) / self (S) variable ops read/write it at byte offset 4*member
 * (the PINNED dword-index rule). Pass NULL to unbind, which restores the
 * pre-binding behaviour (I_SELF and the M/S ops fault). The buffer is BORROWED
 * and must outlive the VM. NULL vm is a no-op.
 */
void PcodeVm_SetSelfEntity(PcodeVm *vm, void *entity);

/* Run bytecode `code[0..len)` starting at `entryPc` until the entry frame's
 * I_RET / I_END, the step cap, or a fault. Returns 0 on clean stop, nonzero on
 * fault/truncation. Branch targets resolve as: target = address-of-offset-field
 * + int16 (the decoder's convention). Implements the stack/arith/compare/jump/
 * convert opcodes, GLOBAL (G) / LOCAL (L) variable access, and calls
 * (I_CALL/I_CALLD with a bounded exec-frame stack; I_RET pops a frame). Prims,
 * natural (N) / member (M) / self (S) variable access, the alternate-self calls
 * (I_CALLAS/I_CALLDAS), I_JTAB and I_RAND still fault as unimplemented. */
int PcodeVm_Execute(PcodeVm *vm, const uint8_t *code, size_t len, size_t entryPc);

#endif /* TNP_PCODE_VM_H */
