/*
 * vm.h — shared value/runtime types for the pcode interpreter (coordinator-provided).
 *
 * The VM is the stack machine PC_Interpret (FUN_00455a40) runs:
 *   - a value stack (global DAT_006d4924; stack pointer index 0x100),
 *   - per-slot type tags (+0x80 from the stack, tags 1=int 2=float 3=string 4=code),
 *   - an exec/locals stack (DAT_006d4a68, SP at index 0x100) whose per-frame window
 *     is the LOCAL (L) scope: `DAT_006d4a68[v + frameBase]`, where frameBase is
 *     PC_Interpret's second parameter. CALL copies routine arguments from the value
 *     stack into that window, so arguments are L scope, never N scope.
 *   - a per-object natural-variable table (DAT_0052e5f0, the object's Nats info
 *     table) which is the NATURAL (N) scope: `*(DAT_0052e5f0 + 8 + n*0x10)` is a
 *     lazily created variable block whose value lives at +0xc. N is module-level
 *     engine-provided data (rcc.txt:65-69), NOT call state.
 * See research/notes/analysis/pcode-calling.md for the citations.
 *
 * This header is the seam between two modules:
 *   values.c  — pure typed-value semantics (arith / compare / convert), no VM state.
 *   vm.c      — the fetch/decode/dispatch loop over the value stack.
 *
 * Types are shared; each module implements only its own functions.
 *
 * Provenance: spec-derived (GPL v2 posture), from pcode-calling.md and entity-members.md.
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
 * Natural (N) scope capacity. The engine indexes its Nats table with the raw
 * operand byte (`DAT_0052e5f0 + 8 + n*0x10`, PC_Interpret cases 0x23..0x27 /
 * 0x3c..0x40), so 256 slots is the widest a one-byte operand can ever address.
 */
#define PC_NATS_MAX    256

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

/*
 * The engine's entity array (DAT_005245d0) is a flat 512-slot array of 444-byte
 * entities (MM_Malloc(0x37800,"a_actors"); 0x37800 / 444 = 512). The VM now
 * addresses members through an INDEX into that array, exactly as the engine does
 * — DAT_005245d0 + (entityIndex*0x6f + memberIndex)*4, i.e.
 *   poolBase + entityIndex*444 + memberIndex*4.
 * I_SELF pushes the self INDEX (the engine's DAT_006d4a64), the self (S) ops
 * address that index, and the member (M) ops address the entity index they pop.
 * A valid entity index is 0 .. PC_ENTITY_MAX_SLOTS-1. See entity-members.md.
 */
#define PC_ENTITY_MAX_SLOTS    512

/* Call / exec frames (rcc-pcode.md "Routine frame"; doc/rccobj.txt:40-48 as
 * corrected by PC_Interpret's CALL epilogue, LAB_00458597).
 *
 * The engine keeps one exec/locals stack (DAT_006d4a68, SP at index 0x100) and
 * tiles it: a CALL sets the callee's frame base to the current exec SP and then
 * advances that SP by the routine's declared locals size, so frame windows are
 * contiguous and disjoint, and the callee's locals are
 * `DAT_006d4a68[v + frameBase]`. PcodeVm mirrors that with one shared locals[]
 * array: a frame owns locals[localsBase .. localsBase + window) where window is
 * the frame's declared locals count (localCount, defaulting to
 * PC_LOCALS_PER_FRAME when nothing declares one), and a CALL starts the callee at
 * localsBase + window — the same tiling, with the array bound checked instead of
 * the engine's absence of checks. The entry frame is depth 1 with base 0, exactly
 * like PC_Interpret's callers, which pass frameBase = 0
 * (e.g. PC_Con_RunService: PC_Interpret(routineAddr + 1 + objectBase, 0)). */
#define PC_FRAME_MAX          16
#define PCVM_RETAIL_STEPS     19999   /* PC_Interpret 0x455a40 ends a routine here: "Runaway Loop in routine" */
#define PC_LOCALS_PER_FRAME    4   /* default window when no locals count is declared */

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

/*
 * One natural (N-scope) variable slot.
 *
 * The engine's natural is a per-object variable declared with the RCC `natural`
 * keyword — "Naturals are data provided by the game engine" (rcc.txt:65-69) — and
 * it lives in the object's Nats info-table, NOT in a call frame:
 *   record n = DAT_0052e5f0 + n*0x10   (name at +0, valueType at +4, block ptr at +8)
 *   block    = MM_Malloc(0x24,"unnatural") via PC_CreateObjectVars (0x459a60),
 *              registered as a console variable; value dword at +0xc, string data
 *              pointer at +8, flags at +0x18 with bit 8 = read-only.
 * Every N-scope opcode lazily creates the block when the pointer is NULL, and a
 * write to a block whose read-only bit is set prints
 * "Attempted write to Read Only Natural %s" and stores nothing
 * (PC_Interpret cases 0x3c..0x40). `readOnly` is that bit; the engine sets it when
 * it registers an engine-owned natural, so the port exposes PcodeVm_SetNatReadOnly()
 * as the equivalent knob (default: writable).
 */
typedef struct {
    PcodeValue value;            /* stored value; tag PCV_VOID until first written */
    uint8_t    readOnly;         /* engine var+0x18 bit 8 equivalent               */
} PcodeNat;

/* ---- values.c — typed-value semantics (no VM state) ------------------- *
 * Each returns 0 on success, nonzero on a type error.
 * `op` is a PCODE_OPCODE_* value (add/sub/.. /teq../cvif/cvfi). */
int Pcode_ValueArith   (int op, PcodeValue a, PcodeValue b, PcodeValue *out);
int Pcode_ValueCompare (int op, PcodeValue a, PcodeValue b, int *outBool);
int Pcode_ValueConvert (int op, PcodeValue in, PcodeValue *out);
/* The engine's one float -> integer rule: round to nearest even (values.c). */
int32_t Pcode_FloatToInt(float f);

/*
 * One saved exec frame. A CALL stores the caller's resume state here so I_RET
 * can restore it; the callee then runs in the next locals window. The engine
 * pushes exactly this triple, in this order, onto DAT_006d4a68 (CALL epilogue
 * LAB_00458597: self, return pc, frame base) and pops it in reverse on I_RET
 * (case 0x7c). The self slot is the frame's self / alternate-self context — the
 * pool base + index + resolved pointer that were current at the CALL, restored on
 * return. I_CALLAS (case 0x89) installs an alternate self when it enters a routine
 * and I_RET restores the caller's, so the saved triple is what makes that scoping
 * work; I_CALLDAS has no case in PC_Interpret at all and still faults.
 */
typedef struct {
    size_t   returnPc;        /* pc to resume in the caller (just past the CALL) */
    int      savedLocalCount; /* caller's localCount, restored on I_RET          */
    int      localsBase;      /* caller's locals[] window base, restored on I_RET */
    void    *selfEntity;      /* resolved self pointer at CALL                    */
    void    *selfPoolBase;    /* entity pool base at CALL                         */
    int      selfIndex;       /* self index at CALL                               */
    int      selfPoolCount;   /* valid pool length at CALL (shim restore)         */
} PcodeFrame;

/* ---- vm.c — execution state + loop ------------------------------------ */
typedef struct {
    PcodeValue stack[PC_STACK_MAX];
    int        sp;               /* number of live slots (0..PC_STACK_MAX) */
    int        fault;            /* set on stack under/overflow or bad op */
    /* Variable access (G/L scopes). Indices in the bytecode are the slot index. */
    PcodeValue globals[PC_GLOBALS_MAX];
    int        globalCount;      /* set from the object's Globals table when known */
    PcodeValue locals[PC_LOCALS_MAX];
    int        localCount;       /* current frame's declared locals count = its window
                                  * size; 0 means "undeclared" -> PC_LOCALS_PER_FRAME.
                                  * A CALL sets it from the routine entry header and
                                  * I_RET restores the caller's value. */
    /* Natural (N) scope: one slot per `natural` declared by the bound object,
     * indexed by the operand byte (the engine's DAT_0052e5f0 Nats table). Set from
     * the object's Nats count when bound (PcodeVm_BindObject); an unbound VM bounds
     * N access by PC_NATS_MAX capacity instead, exactly like globals[]. */
    PcodeNat   nats[PC_NATS_MAX];
    int        natCount;

    /* self/entity context. The engine indexes a flat 512-slot array of 444-byte
     * entities (DAT_005245d0) with the self INDEX (DAT_006d4a64) and the index the
     * M-scope ops pop; the port mirrors that with a pool base + index rather than a
     * single borrowed entity. entityPoolBase is the base of that array and is NULL
     * until an entity is bound (PcodeVm_SetSelf / PcodeVm_SetSelfEntity); while it
     * is NULL, I_SELF and the member (M) / self (S) variable ops FAULT. selfIndex is
     * the current self index — I_SELF pushes it and the S ops address it — and the
     * M ops address the entity index they pop, both as poolBase + index*444 +
     * member*4. selfEntity is the resolved pointer to the self entity
     * (entityPoolBase + selfIndex*444), kept so host prims that read the self
     * entity directly (prims.c self_member_dword) keep working unchanged. All
     * BORROWED (caller-owned): the pool must outlive the VM. */
    void      *entityPoolBase;
    int        selfIndex;
    int        selfPoolCount;  /* real pool size for index bounds (0 = unbound) */
    void      *selfEntity;
    /* Call / exec frames. frameDepth counts the active frames INCLUDING the entry
     * frame (PcodeVm_Execute sets it to 1 on entry); localsBase is the current
     * frame's base offset into locals[], and the frame's window is
     * locals[localsBase .. localsBase + localCount) (localCount 0 -> the default
     * window). A CALL starts the callee at localsBase + window, which is the
     * port's stand-in for the engine's exec-stack pointer, so windows tile without
     * overlapping. frames[d] holds the caller state that returning from frame d
     * restores. Bounded by PC_FRAME_MAX: a deeper call faults rather than
     * overflowing, and so does a window that would run past locals[]. */
    PcodeFrame frames[PC_FRAME_MAX];

    /* Process control (I_SUS / I_DLY). `clock` is the CurrentTime console variable
     * (_DAT_006bc66c) that I_DLY reads when the entity's next-think is negative; the
     * tick driver refreshes it before every run. I_SUS sets `suspended` and leaves
     * the resume pc plus the whole live stack/locals/frame state in the VM, for the
     * driver to save (retail's 0x810-byte "PCsav" block) and hand back to
     * PcodeVm_Resume. Both are clean stops (return 0) once an entity is bound. */
    float      clock;
    int        suspended;
    size_t     faultPc;          /* code[] index of the instruction that faulted  */
    size_t     resumePc;
    int        frameDepth;
    int        localsBase;
    int        maxSteps;         /* instructions in one run at most; 0 = the port's own cap */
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
 * Bind the VM's self entity by INDEX into an entity pool — the engine's model.
 * `poolBase` is the base of a flat array of PC_ENTITY_SIZE_BYTES (444) byte
 * entities and `index` selects one slot (0 .. PC_ENTITY_MAX_SLOTS-1). I_SELF
 * pushes the index as a PCV_ENTITY; the self (S) ops address
 * poolBase + index*444 + member*4 and the member (M) ops address the entity index
 * they pop from the same pool (the PINNED dword-index rule, entity-members.md).
 * Pass a NULL poolBase (or an out-of-range index) to unbind, which restores the
 * pre-binding behaviour (I_SELF and the M/S ops fault). The pool is BORROWED and
 * must outlive the VM. NULL vm is a no-op.
 */
void PcodeVm_SetSelf(PcodeVm *vm, void *poolBase, int index);

/*
 * Compatibility shim for callers that hold a single entity buffer and no pool.
 * Binds `entity` as a one-slot pool: the derived self index is 0, so member
 * access addresses entity + 4*member exactly as the earlier single-entity model
 * did and I_SELF pushes index 0. Prefer PcodeVm_SetSelf when a real pool base and
 * slot index are available (that is what reproduces the engine's cross-entity
 * addressing). Pass NULL to unbind. The buffer is BORROWED and must outlive the
 * VM. NULL vm is a no-op.
 */
void PcodeVm_SetSelfEntity(PcodeVm *vm, void *entity);

/*
 * Mark natural variable `index` read-only (or writable again). This is the port's
 * equivalent of the engine's read-only bit on a natural's variable block
 * (var+0x18 bit 8): a deposit / alter / inc / dec on a read-only natural stores
 * nothing and faults, where retail prints
 * "Attempted write to Read Only Natural %s" and keeps running
 * (PC_Interpret cases 0x3c..0x40). Out-of-range indices are ignored. NULL vm is a
 * no-op. N slots start writable.
 */
void PcodeVm_SetNatReadOnly(PcodeVm *vm, unsigned index, int readOnly);

/*
 * Push one value onto the VM's value stack — the public form of the interpreter's
 * internal push helper. This is the seam that lets a MULTI-VALUE host prim
 * (PcodePrimMultiFn, prims.h) publish more than one result: the single-return prim
 * contract (PcodePrimFn, one *ret) can only ever hand back one value, but prims
 * such as `keyNormalFor` (three floats) and `manyKeyValuesFor` (N floats + a count)
 * push several directly, exactly as the retail natives write successive slots into
 * the shared value stack (PC_Prim_keyNormalFor @ 0x453400, PC_Prim_manyKeyValuesFor
 * @ 0x4535b0, each advancing DAT_006d4924's stack pointer once per pushed slot).
 *
 * Bounds are enforced: a push at a full stack (sp == PC_STACK_MAX) sets the VM's
 * stack-overflow fault and returns nonzero WITHOUT writing, so a multi-value prim
 * that runs off the end faults the VM rather than corrupting memory. The prim must
 * check this return and stop pushing (and return a fault code) when it is nonzero.
 * Returns 0 on success, nonzero on overflow. A NULL vm is a no-op returning nonzero.
 */
int PcodeVm_Push(PcodeVm *vm, PcodeValue value);

/*
 * Fault classification probe (measurement instrumentation; vm.c owns the definition).
 *
 * A measurement harness may install this to observe every type-error and
 * unimplemented-opcode fault AT ITS SOURCE: the opcode byte, the fault code, and
 * the two tags involved. `fromTag` is the stored / first-operand tag and `toTag`
 * the declared / second-operand tag; either is -1 when the fault site has only one
 * tag in play. The hook observes only — it cannot change execution, and it is
 * called exactly once per fault, immediately before the VM stops. NULL (the only
 * state a shipped build ever has) costs one predictable branch on a path that
 * already stops the VM.
 */
extern void (*PcodeVm_FaultProbe)(unsigned opcode, int fault, int fromTag, int toTag);

/* Run bytecode `code[0..len)` starting at `entryPc` until the entry frame's
 * I_RET / I_END, the step cap, or a fault. Returns 0 on clean stop, nonzero on
 * fault/truncation. Branch targets resolve as: target = address-of-offset-field
 * + int16 (the decoder's convention). Implements the stack/arith/compare/jump/
 * convert opcodes, GLOBAL (G) / LOCAL (L) / NATURAL (N) variable access, and calls
 * (I_CALL/I_CALLD with a bounded exec-frame stack; the routine entry header's
 * arg count moves arguments from the value stack into the callee's locals; I_RET
 * pops a frame). Prims dispatch through the bound object's Prims table, and
 * I_JTAB walks its JT record chain (Pcode_WalkJumpTable). Variable access follows
 * the engine's permissive rule: an extract is a raw DWORD copy tagged by the
 * opcode's own type letter and a deposit converts only between int and float, so
 * neither faults a declared/stored type disagreement — the engine's variable
 * storage carries no tags to disagree with. A string slot holds a string-table
 * INDEX, never a pointer, so a resolved PCV_STRING is stored as its index and a
 * pointer with no table identity faults rather than truncating to a dword. The
 * member (M) / self (S) variable ops need a bound entity, and I_CALLDAS and I_RAND
 * still fault as unimplemented (I_CALLDAS has no case in PC_Interpret, so there is
 * nothing to pin). */
int PcodeVm_Execute(PcodeVm *vm, const uint8_t *code, size_t len, size_t entryPc);

/*
 * Continue a process stopped by I_SUS. The caller has put the saved stack, locals
 * and frames back into `vm` and rebound self; `resumePc` is an index into `code`
 * like entryPc. Retail: PC_Interpret(PCsav[0] + objectBase, PCsav[1]) after copying
 * both stacks back (PC_RunEntityMessages 0x459510). Returns as PcodeVm_Execute.
 */
int PcodeVm_Resume(PcodeVm *vm, const uint8_t *code, size_t len, size_t resumePc);

#endif /* TNP_PCODE_VM_H */
