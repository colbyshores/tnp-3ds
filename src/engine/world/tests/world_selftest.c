/*
 * world_selftest.c — validation for the runtime tick driver (world.c).
 * Synthetic and asset-less: every script is hand-assembled bytecode, every
 * entity comes from Entity_Spawn, and the only .RPC object is one built in
 * memory and parsed by the real Object_Load. `make check` needs no game data.
 *
 * What is proven here, in order:
 *   1. World_Tick runs each live entity's pinned entry with that entity bound as
 *      self, and each entity's own member changes (the selfIndex half of the
 *      binding, which is PINNED as DAT_006d4a64 = slot index).
 *   2. One entity's fault does not stop the others, and the fault is attributed
 *      to its own slot.
 *   3. The value stack / call frames do NOT bleed between entities, while script
 *      globals DO persist — the two halves of PD-W1 (one VM per tick, not one per
 *      entity).
 *   4. A prim called from a script bumps a host counter, and a prim that removes
 *      its own entity is detected after the run.
 *   5. The pinned actortype -> Services-table entry rule (codeAddr + 1) resolves
 *      and runs against a real parsed object.
 *   6. The knobs: unbound slots, the per-tick budget, the think gate, and the
 *      argument validation on the bind path.
 *   7. The PINNED per-frame entry: an entity whose member 24 (entity+0x60) is set
 *      to a routine offset runs that routine every World_Tick (the behaviour loop
 *      closed by analysis/pcode-dispatch.md), a zero-+0x60 entity is skipped, and
 *      an out-of-range +0x60 (or one with no object bound) faults cleanly and is
 *      isolated to its own slot.
 *
 * Provenance: original.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "world.h"
#include "../entity/entity.h"
#include "../pcode/vm.h"
#include "../pcode/object.h"
#include "../pcode/prims.h"
#include "rccobj.h"   /* the frozen RCCInstruction_t enum the bytecode is assembled from */
#include "pal.h"      /* PAL_Mem_Alloc/Free + PAL_Log — stubbed below, no real PAL */

/* vm.c exports this without declaring it in vm.h (see world.c). */
extern const char *PcodeVm_FaultText(int fault);

/* ------------------------------------------------------------------------ */
/* PAL stubs — object.c needs PAL_Mem_Alloc/Free, prims.c's default sink     */
/* needs PAL_Log. Same approach as pcode/tests/vm_selftest.c: linking the    */
/* real libpal.a would drag in SDL for one printf-shaped function.           */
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
    (void)msg;
}

/* ------------------------------------------------------------------------ */
/* Harness                                                                   */
/* ------------------------------------------------------------------------ */

static int checks;
static int failures;

/* CHECK with a message, or CHECK alone (the condition is stringified). */
#define CHECK(...) CHECK_PICK(__VA_ARGS__, #__VA_ARGS__)
#define CHECK_PICK(cond, msg, ...)                                            \
    do {                                                                      \
        checks++;                                                             \
        if (!(cond)) {                                                        \
            failures++;                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));           \
        }                                                                     \
    } while (0)

#define CHECKF(cond, ...)                                                     \
    do {                                                                      \
        char msg_[192];                                                       \
        snprintf(msg_, sizeof msg_, __VA_ARGS__);                             \
        CHECK(cond, msg_);                                                    \
    } while (0)

/* Member used for the per-entity writes: entity+0xec, the pinned health dword
 * (entity.h ENTITY_O_HEALTH). Any script-visible dword would do; this one has a
 * name, which makes the assertions readable. */
#define TEST_MEMBER (ENTITY_O_HEALTH / 4u)

/* ------------------------------------------------------------------------ */
/* Bytecode assembler                                                        */
/* ------------------------------------------------------------------------ */

typedef struct {
    uint8_t code[512];
    size_t  len;
} Asm;

static void asm_reset(Asm *a)
{
    memset(a->code, 0, sizeof a->code);
    a->len = 0;
}

static void asm_b(Asm *a, unsigned byte)
{
    a->code[a->len++] = (uint8_t)byte;
}

static void asm_u32(Asm *a, uint32_t u)
{
    a->code[a->len++] = (uint8_t)(u & 0xffu);
    a->code[a->len++] = (uint8_t)((u >> 8) & 0xffu);
    a->code[a->len++] = (uint8_t)((u >> 16) & 0xffu);
    a->code[a->len++] = (uint8_t)(u >> 24);
}

/* `PSHID value; DPSI member; RET 0` — write one int into the self entity. */
static void asm_write_self_int(Asm *a, int32_t value, unsigned member)
{
    asm_reset(a);
    asm_b(a, I_PSHID); asm_u32(a, (uint32_t)value);
    asm_b(a, I_DPSI);  asm_b(a, member);
    asm_b(a, I_RET);   asm_b(a, 0u);
}

/* `RET 0` — a routine that does nothing and stops cleanly. */
static void asm_noop(Asm *a)
{
    asm_reset(a);
    asm_b(a, I_RET); asm_b(a, 0u);
}

/* `ABORT` — the compiler's own error terminator; the VM stops with its own code. */
static void asm_abort(Asm *a)
{
    asm_reset(a);
    asm_b(a, I_ABORT);
}

/* `PSHID value; RET 0` — leaves a value on the stack (bleed probe). */
static void asm_push_and_stop(Asm *a, int32_t value)
{
    asm_reset(a);
    asm_b(a, I_PSHID); asm_u32(a, (uint32_t)value);
    asm_b(a, I_RET);   asm_b(a, 0u);
}

/* `DPSI member; RET 0` — faults with a stack underflow unless the driver has
 * left a foreign value on the stack for it to steal. */
static void asm_deposit_top(Asm *a, unsigned member)
{
    asm_reset(a);
    asm_b(a, I_DPSI); asm_b(a, member);
    asm_b(a, I_RET);  asm_b(a, 0u);
}

/* `PUSHC <codeValue>; CALL; RET 0` — call a prim by object identity. */
static void asm_call_prim(Asm *a, int32_t codeValue)
{
    asm_reset(a);
    asm_b(a, I_PUSHC); asm_u32(a, (uint32_t)codeValue);
    asm_b(a, I_CALL);
    asm_b(a, I_RET);   asm_b(a, 0u);
}

/* `PSHID 1; DPGI g; RET 0` — write a script global (module state). */
static void asm_write_global(Asm *a, int32_t value, unsigned global)
{
    asm_reset(a);
    asm_b(a, I_PSHID); asm_u32(a, (uint32_t)value);
    asm_b(a, I_DPGI);  asm_b(a, global);
    asm_b(a, I_RET);   asm_b(a, 0u);
}

/* `EXGI g; PSHID delta; ADD; DPGI g; RET 0` — read-modify-write a global, which
 * only works if the previous entity's write is still visible. */
static void asm_bump_global(Asm *a, int32_t delta, unsigned global)
{
    asm_reset(a);
    asm_b(a, I_EXGI);  asm_b(a, global);
    asm_b(a, I_PSHID); asm_u32(a, (uint32_t)delta);
    asm_b(a, I_ADD);
    asm_b(a, I_DPGI);  asm_b(a, global);
    asm_b(a, I_RET);   asm_b(a, 0u);
}

/* `EXSI member; PSHID delta; ADD; DPSI member; RET 0` — read-modify-write the
 * SELF entity's member: the per-frame counter increment. EXSI pushes the self
 * member (self scope, no entity pop), DPSI pops the value and stores it back to
 * the self member — the engine's self-scope pair (entity-members.md §0). */
static void asm_bump_self_int(Asm *a, int32_t delta, unsigned member)
{
    asm_reset(a);
    asm_b(a, I_EXSI);  asm_b(a, member);
    asm_b(a, I_PSHID); asm_u32(a, (uint32_t)delta);
    asm_b(a, I_ADD);
    asm_b(a, I_DPSI);  asm_b(a, member);
    asm_b(a, I_RET);   asm_b(a, 0u);
}

/* ------------------------------------------------------------------------ */
/* Host prims used by the tests                                              */
/* ------------------------------------------------------------------------ */

static int g_tick_calls;
static int g_destroy_calls;
static EntityPool *g_destroy_pool;
static int         g_destroy_slot = -1;

static int prim_tickcount(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    (void)vm; (void)args; (void)argc;
    ret->tag = PCV_VOID;
    g_tick_calls++;
    return 0;
}

/* Stands in for the engine's `remove` prim: takes the entity out of the pool. */
static int prim_remove_self(PcodeVm *vm, const PcodeValue *args, int argc, PcodeValue *ret)
{
    (void)vm; (void)args; (void)argc;
    if (g_destroy_pool != NULL && g_destroy_slot >= 0) {
        Entity_Destroy(g_destroy_pool, g_destroy_slot);
        g_destroy_calls++;
    }
    ret->tag = PCV_VOID;
    return 0;
}

/* ------------------------------------------------------------------------ */
/* A synthetic .RPC object: one service, two prims, four globals.            */
/*                                                                         */
/* The service's codeAddr points at real bytecode in the object's own code */
/* region, so World_BindActorType can resolve it and the VM can run it. The */
/* first byte of a service entry is the routine's locals reserve, which the */
/* engine skips by entering at codeAddr + 1 (decomp:82180) — the buffer     */
/* below reproduces that shape exactly.                                    */
/* ------------------------------------------------------------------------ */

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

/* The value the in-object service writes into the entity member. */
#define SVC_WRITTEN_VALUE 46623

static size_t build_world_object(ObjBuf *b, uint32_t *outServiceAddr,
                                 uint32_t *outThinkAddr, uint32_t *outPrimAddr)
{
    size_t   infoField;
    uint32_t codeAddr;
    uint32_t thinkAddr;
    uint32_t primAddr;
    uint32_t strName;
    uint32_t infoOffset;

    memset(b, 0, sizeof *b);
    ob_str(b, OBJECT_MAGIC);                    /* 8 bytes incl NUL */
    ob_u32(b, OBJECT_MAJOR_REQUIRED);           /* major 2 */
    ob_u32(b, OBJECT_MINOR_PREFERRED);          /* minor 17, no warning */
    infoField = b->n;
    ob_u32(b, 0u);                              /* infoOffset placeholder */

    /* --- code region, starting at OBJECT_HEADER_SIZE (0x14) ------------ */
    codeAddr = (uint32_t)b->n;
    ob_u8(b, 0u);                               /* service locals reserve (skipped) */
    ob_u8(b, (uint8_t)I_PSHID); ob_u32(b, (uint32_t)SVC_WRITTEN_VALUE);
    ob_u8(b, (uint8_t)I_DPSI);  ob_u8(b, (uint8_t)TEST_MEMBER);
    ob_u8(b, (uint8_t)I_RET);   ob_u8(b, 0u);
    ob_u8(b, (uint8_t)I_NOP);                   /* keeps the code region past RET's operand */

    /* A per-frame "think" routine: bump the self entity's TEST_MEMBER by 1. The
     * driver enters a routine at codeAddr + 1 (the pinned entry rule), so the
     * first byte is a header/locals-reserve placeholder the VM never executes.
     * Depositing this address into entity+0x60 (member 24) makes it the entity's
     * per-frame routine — the behaviour loop analysis/pcode-dispatch.md pins. */
    thinkAddr = (uint32_t)b->n;
    ob_u8(b, 0u);                               /* routine header (skipped by +1) */
    ob_u8(b, (uint8_t)I_EXSI);  ob_u8(b, (uint8_t)TEST_MEMBER);
    ob_u8(b, (uint8_t)I_PSHID); ob_u32(b, 1u);
    ob_u8(b, (uint8_t)I_ADD);
    ob_u8(b, (uint8_t)I_DPSI);  ob_u8(b, (uint8_t)TEST_MEMBER);
    ob_u8(b, (uint8_t)I_RET);   ob_u8(b, 0u);

    /* A per-frame routine that calls the "tickcount" prim (object identity -1),
     * the "calls a counter prim" variant of the per-frame routine. */
    primAddr = (uint32_t)b->n;
    ob_u8(b, 0u);                               /* routine header (skipped by +1) */
    ob_u8(b, (uint8_t)I_PUSHC); ob_u32(b, 0xffffffffu);  /* code value -1 = tickcount */
    ob_u8(b, (uint8_t)I_CALL);
    ob_u8(b, (uint8_t)I_RET);   ob_u8(b, 0u);

    /* --- string heap --------------------------------------------------- */
    strName = (uint32_t)b->n;
    ob_str(b, "worldtest.s");

    /* --- info table ---------------------------------------------------- */
    infoOffset = (uint32_t)b->n;
    ob_patch32(b, infoField, infoOffset);

    ob_u32(b, 1u);                              /* services */
    ob_str(b, "def_sprite"); ob_u32(b, codeAddr); ob_u16(b, 0u);

    ob_u32(b, 0u);                              /* routines */

    ob_u32(b, 2u);                              /* prims */
    ob_str(b, "tickcount"); ob_u16(b, 0xffffu); ob_u8(b, 0u);   /* code value -1 */
    ob_str(b, "remove");    ob_u16(b, 0xfffeu); ob_u8(b, 0u);   /* code value -2 */

    ob_u32(b, 0u);                              /* nats */
    ob_u32(b, OBJECT_ENTITY_SIZE_ENGINE);       /* entsize 444 */
    ob_u32(b, 4u);                              /* globals */
    ob_u32(b, 1u);                              /* strings */
    ob_u32(b, strName);

    if (outServiceAddr != NULL) {
        *outServiceAddr = codeAddr;
    }
    if (outThinkAddr != NULL) {
        *outThinkAddr = thinkAddr;
    }
    if (outPrimAddr != NULL) {
        *outPrimAddr = primAddr;
    }
    return b->n;
}

/* ------------------------------------------------------------------------ */
/* 1. Each live entity runs its own entry against its own 444 bytes          */
/* ------------------------------------------------------------------------ */

static void test_per_entity_self_binding(void)
{
    static EntityPool pool;
    static World      world;
    int      slots[3];
    int      i;
    int      runs;
    const WorldStats *st;
    Asm      a;
    int      want[3] = { 111, 222, 333 };

    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);

    for (i = 0; i < 3; i++) {
        static uint8_t copy[3][64];
        size_t n;

        slots[i] = Entity_Spawn(&pool, (float)i, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        CHECKF(slots[i] >= 0, "spawn %d failed (%d)", i, slots[i]);
        asm_write_self_int(&a, want[i], TEST_MEMBER);
        n = a.len;
        memcpy(copy[i], a.code, n);   /* the assembler buffer is shared, so each slot owns a copy */
        CHECKF(World_SetScript(&world, slots[i], copy[i], n, 0, "writer") == WORLD_OK,
               "bind %d failed", i);
        CHECK(Entity_GetInt(Entity_At(&pool, slots[i]), TEST_MEMBER) == 0);
    }

    runs = World_Tick(&world, 1.0f / 60.0f);
    CHECKF(runs == 3, "expected 3 runs, got %d", runs);
    for (i = 0; i < 3; i++) {
        int got = Entity_GetInt(Entity_At(&pool, slots[i]), TEST_MEMBER);
        CHECKF(got == want[i], "slot %d member = %d, want %d (self was not bound per entity)",
               slots[i], got, want[i]);
    }
    st = World_Stats(&world);
    CHECK(st != NULL && st->faults == 0u);
    CHECK(st != NULL && st->runs == 3u);
    CHECK(st != NULL && st->ticks == 1u);
    CHECKF(World_Time(&world) > 0.0f && World_Time(&world) < 1.0f,
           "clock did not advance by dt (%g)", (double)World_Time(&world));

    /* A second tick runs the same entries again — the driver is reentrant. */
    runs = World_Tick(&world, 1.0f / 60.0f);
    CHECKF(runs == 3, "second tick ran %d", runs);
}

/* ------------------------------------------------------------------------ */
/* 2. Fault isolation                                                        */
/* ------------------------------------------------------------------------ */

static void test_fault_isolation(void)
{
    static EntityPool pool;
    static World      world;
    int      slots[4];
    int      i;
    int      runs;
    int      badSlot;
    Asm      a;
    const WorldStats *st;

    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);

    for (i = 0; i < 4; i++) {
        slots[i] = Entity_Spawn(&pool, 0.0f, 0.0f, (float)i, 0.0f, 0.0f, 0.0f);
        CHECKF(slots[i] >= 0, "spawn %d failed", i);
    }
    badSlot = slots[1];

    /* Entity 1 aborts; the other three write their own value. */
    for (i = 0; i < 4; i++) {
        static uint8_t copy[4][64];
        size_t n;

        if (i == 1) {
            asm_abort(&a);
        } else {
            asm_write_self_int(&a, 900 + i, TEST_MEMBER);
        }
        n = a.len;
        memcpy(copy[i], a.code, n);
        CHECK(World_SetScript(&world, slots[i], copy[i], n, 0, i == 1 ? "aborter" : "writer")
              == WORLD_OK);
    }

    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 4, "the faulting entity must not stop the sweep (runs=%d)", runs);
    for (i = 0; i < 4; i++) {
        int got = Entity_GetInt(Entity_At(&pool, slots[i]), TEST_MEMBER);
        if (i == 1) {
            CHECKF(got == 0, "faulting entity should be untouched, got %d", got);
        } else {
            CHECKF(got == 900 + i, "slot %d member = %d, want %d", slots[i], got, 900 + i);
        }
    }
    st = World_Stats(&world);
    CHECKF(st != NULL && st->faults == 1u, "expected 1 fault, got %u",
           st ? st->faults : 0u);
    CHECKF(World_SlotFaults(&world, badSlot) == 1u, "fault not attributed to its own slot");
    for (i = 0; i < 4; i++) {
        if (i != 1) {
            CHECKF(World_SlotFaults(&world, slots[i]) == 0u,
                   "clean slot %d carries a fault", slots[i]);
        }
    }
    CHECKF(st != NULL && st->lastFaultSlot == badSlot, "lastFaultSlot not recorded");

    /* And the next tick still runs everything, including the faulting one. */
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 4, "tick after a fault ran %d", runs);
    CHECKF(World_SlotFaults(&world, badSlot) == 2u, "second fault not counted");
    CHECKF(World_FaultCount(&world) == 2u, "total faults = %u", World_FaultCount(&world));
}

/* ------------------------------------------------------------------------ */
/* 3. PD-W1 — transient state resets, module state persists                  */
/* ------------------------------------------------------------------------ */

static void test_no_stack_bleed_globals_persist(void)
{
    static EntityPool pool;
    static World      world;
    int      a1, a2, b1, b2;
    Asm      code;
    int      runs;

    /* --- value stack must NOT bleed ------------------------------------ */
    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);
    a1 = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    a2 = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    {
        static uint8_t pusher[64], stealer[64];
        size_t n;

        asm_push_and_stop(&code, 777);
        n = code.len; memcpy(pusher, code.code, n);
        CHECK(World_SetScript(&world, a1, pusher, n, 0, "pusher") == WORLD_OK);

        asm_deposit_top(&code, TEST_MEMBER);
        n = code.len; memcpy(stealer, code.code, n);
        CHECK(World_SetScript(&world, a2, stealer, n, 0, "stealer") == WORLD_OK);
    }
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "runs=%d", runs);
    /* The stealer pops with an empty stack: underflow proves the driver reset it. */
    CHECKF(World_SlotFaults(&world, a2) == 1u,
           "second entity stole the first entity's stack value (no reset)");
    CHECKF(Entity_GetInt(Entity_At(&pool, a2), TEST_MEMBER) == 0,
           "foreign value was written into the second entity");

    /* --- script globals MUST bleed (module state, PD-W1) --------------- */
    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);
    b1 = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    b2 = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    {
        static uint8_t writer[64], bumper[64];
        size_t n;

        asm_write_global(&code, 10, 0);
        n = code.len; memcpy(writer, code.code, n);
        CHECK(World_SetScript(&world, b1, writer, n, 0, "writer") == WORLD_OK);

        asm_bump_global(&code, 5, 0);
        n = code.len; memcpy(bumper, code.code, n);
        CHECK(World_SetScript(&world, b2, bumper, n, 0, "bumper") == WORLD_OK);
    }
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "runs=%d", runs);
    CHECKF(World_FaultCount(&world) == 0u, "globals test faulted (%u)",
           World_FaultCount(&world));
    /* The second entity read 10 and wrote 15: the global survived the boundary. */
    CHECKF(world.vm.globals[0].v.i == 15,
           "global 0 = %d, want 15 (globals must persist across entities)",
           world.vm.globals[0].v.i);
}

/* ------------------------------------------------------------------------ */
/* 4. Prims: a counter prim, and a prim that removes its own entity          */
/* ------------------------------------------------------------------------ */

static void test_prims(void)
{
    static EntityPool pool;
    static World      world;
    static ObjBuf     ob;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    object_result     or_;
    int      s1, s2;
    Asm      a;
    int      runs;

    PcodePrims_Reset();
    CHECK(PcodePrims_Register("tickcount", -1, 0, prim_tickcount) == PCODE_PRIM_OK);
    CHECK(PcodePrims_Register("remove", -1, 0, prim_remove_self) == PCODE_PRIM_OK);

    {
        size_t len = build_world_object(&ob, NULL, NULL, NULL);
        or_ = Object_Load(ob.d, len, &obj, &warn);
        CHECKF(or_ == OBJECT_OK, "synthetic object rejected: %s", Object_StatusText(or_));
        CHECKF(!warn.minorMismatch && !warn.entitySizeMismatch,
               "synthetic object warned (minor=%d entsize=%d)",
               warn.minorMismatch, warn.entitySizeMismatch);
    }
    if (obj == NULL) {
        return;
    }

    /* Two entities each call the prim once per tick. */
    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    s1 = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s2 = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    {
        static uint8_t caller[64];
        size_t n;

        asm_call_prim(&a, -1);                  /* prim index 0 = "tickcount" */
        n = a.len; memcpy(caller, a.code, n);
        CHECK(World_SetScript(&world, s1, caller, n, 0, "tick") == WORLD_OK);
        CHECK(World_SetScript(&world, s2, caller, n, 0, "tick") == WORLD_OK);
    }
    g_tick_calls = 0;
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "runs=%d", runs);
    CHECKF(g_tick_calls == 2, "prim ran %d times, want 2 (one per entity)", g_tick_calls);
    CHECKF(World_FaultCount(&world) == 0u, "prim tick faulted (%u)", World_FaultCount(&world));
    g_tick_calls = 0;
    (void)World_Tick(&world, 0.016f);
    CHECKF(g_tick_calls == 2, "prim must run again on the next tick, got %d", g_tick_calls);

    /* A prim that removes its own entity is detected after the run. */
    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    s1 = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s2 = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    {
        static uint8_t caller[64], plain[64];
        size_t n;

        asm_call_prim(&a, -2);                  /* prim index 1 = "remove" */
        n = a.len; memcpy(caller, a.code, n);
        CHECK(World_SetScript(&world, s1, caller, n, 0, "remover") == WORLD_OK);

        asm_noop(&a);
        n = a.len; memcpy(plain, a.code, n);
        CHECK(World_SetScript(&world, s2, plain, n, 0, "plain") == WORLD_OK);

        g_destroy_pool = &pool;
        g_destroy_slot = s1;
        g_destroy_calls = 0;
    }
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "runs=%d", runs);
    CHECKF(g_destroy_calls == 1, "remove prim ran %d times", g_destroy_calls);
    CHECKF(!Entity_IsLive(&pool, s1), "entity removed by its own script is still live");
    CHECKF(World_Stats(&world) != NULL && World_Stats(&world)->destroyedDuringRun == 1u,
           "self-destroy not counted");
    CHECKF(World_FaultCount(&world) == 0u, "a self-destroy is not a fault (%u)",
           World_FaultCount(&world));
    /* The surviving entity is still driven on the next tick. */
    g_destroy_slot = -1;
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 1, "after a destroy the sweep ran %d, want 1", runs);

    Object_Free(obj);
    obj = NULL;
    PcodePrims_Reset();
}

/* ------------------------------------------------------------------------ */
/* 5. The pinned actortype -> Services entry rule                            */
/* ------------------------------------------------------------------------ */

static void test_bind_actor_type(void)
{
    static EntityPool pool;
    static World      world;
    static ObjBuf     ob;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    uint32_t          svcAddr = 0;
    int               slot;
    int               rc;
    const WorldScript *s;

    memset(&ob, 0, sizeof ob);
    (void)build_world_object(&ob, &svcAddr, NULL, NULL);
    if (Object_Load(ob.d, ob.n, &obj, &warn) != OBJECT_OK || obj == NULL) {
        CHECK(0, "object load failed in bind test");
        return;
    }

    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

    rc = World_BindActorType(&world, slot, "def_sprite");
    CHECKF(rc == WORLD_OK, "World_BindActorType: %s", World_StatusText((world_result)rc));
    s = World_ScriptAt(&world, slot);
    CHECK(s != NULL && s->bound);
    if (s != NULL && s->bound) {
        /* The retail entry rule: PC_Interpret(codeAddr + 1 + objbase, 0). The
         * driver's entryPc is that +1, expressed inside the object's code region. */
        size_t want = (size_t)(svcAddr - OBJECT_HEADER_SIZE) + 1u;
        CHECKF(s->entryPc == want, "entryPc = %zu, want %zu (codeAddr + 1)",
               s->entryPc, want);
        CHECKF(s->code == obj->code && s->len == obj->codeSize,
               "the code window must be the object's whole code region");
        CHECKF(s->code[s->entryPc] == (uint8_t)I_PSHID,
               "entryPc does not point at the first instruction after the locals byte");
    }

    /* Case-insensitive, like the engine's __strcmpi scan. */
    CHECK(World_BindActorType(&world, slot, "DEF_SPRITE") == WORLD_OK);
    CHECK(World_BindActorType(&world, slot, "no_such_service") == WORLD_ERR_NOTFOUND);

    /* World_RunActorType is the spawn-time call: bind + run once. */
    rc = World_RunActorType(&world, slot, "def_sprite");
    CHECKF(rc == 0, "World_RunActorType returned %d", rc);
    CHECKF(Entity_GetInt(Entity_At(&pool, slot), TEST_MEMBER) == SVC_WRITTEN_VALUE,
           "service did not write its entity: got %d want %d",
           Entity_GetInt(Entity_At(&pool, slot), TEST_MEMBER), SVC_WRITTEN_VALUE);

    /* With no object bound the lookup refuses rather than guessing. */
    World_SetObject(&world, NULL);
    CHECK(World_BindActorType(&world, slot, "def_sprite") == WORLD_ERR_NOOBJ);

    Object_Free(obj);
}

/* ------------------------------------------------------------------------ */
/* 6. Knobs and argument validation                                          */
/* ------------------------------------------------------------------------ */

static void test_knobs_and_validation(void)
{
    static EntityPool pool;
    static World      world;
    Asm      a;
    int      s[3];
    int      i;
    int      runs;
    const WorldStats *st;

    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);
    CHECKF(World_Stats(&world) != NULL && World_Stats(&world)->lastFaultSlot == -1,
           "a fresh World must report no faulting slot");
    for (i = 0; i < 3; i++) {
        s[i] = Entity_Spawn(&pool, (float)i, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }

    /* NULL / out-of-range arguments. */
    CHECK(World_Tick(NULL, 0.016f) == WORLD_ERR_ARG);
    CHECK(World_Tick(&world, 0.016f) >= 0);
    CHECK(World_SetScript(NULL, 0, (const uint8_t *)"\x7c\x00", 2, 0, NULL) == WORLD_ERR_ARG);
    CHECK(World_SetScript(&world, -1, (const uint8_t *)"\x7c\x00", 2, 0, NULL) == WORLD_ERR_ARG);
    CHECK(World_SetScript(&world, WORLD_MAX_SCRIPTS, (const uint8_t *)"\x7c\x00", 2, 0, NULL)
          == WORLD_ERR_ARG);
    CHECK(World_SetScript(&world, s[0], NULL, 4, 0, NULL) == WORLD_ERR_ARG);
    CHECK(World_SetScript(&world, s[0], (const uint8_t *)"\x7c\x00", 2, 2, NULL) == WORLD_ERR_ARG);
    CHECK(World_ScriptAt(&world, -1) == NULL);
    CHECK(World_SlotFaults(&world, -1) == 0u);

    /* Unbound live entities are skipped and counted, not faulted. */
    World_ResetStats(&world);   /* the validation tick above already swept these slots */
    runs = World_Tick(&world, 0.016f);
    st = World_Stats(&world);
    CHECKF(runs == 0, "unbound entities ran %d", runs);
    CHECKF(st != NULL && st->skippedNoScript == 3u, "skippedNoScript = %u",
           st ? st->skippedNoScript : 0u);
    CHECKF(st != NULL && st->faults == 0u, "unbound slots faulted");

    /* Bind all three, then cap the tick with a budget. */
    for (i = 0; i < 3; i++) {
        static uint8_t copy[3][64];
        size_t n;

        asm_write_self_int(&a, 50 + i, TEST_MEMBER);
        n = a.len; memcpy(copy[i], a.code, n);
        CHECK(World_SetScript(&world, s[i], copy[i], n, 0, "w") == WORLD_OK);
    }
    World_ResetStats(&world);
    World_SetEntityBudget(&world, 2u);
    CHECK(World_EntityBudget(&world) == 2u);
    runs = World_Tick(&world, 0.016f);
    st = World_Stats(&world);
    CHECKF(runs == 2, "budget ignored: runs=%d", runs);
    CHECKF(st != NULL && st->skippedBudget == 1u, "skippedBudget = %u",
           st ? st->skippedBudget : 0u);
    World_SetEntityBudget(&world, 0u);
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 3, "budget not lifted: runs=%d", runs);

    /* Think gate (PD-W4): +0x64 in the future is not due, negative is stopped. */
    World_ResetStats(&world);
    World_SetThinkGate(&world, 1);
    CHECK(World_ThinkGate(&world) == 1);
    Entity_SetFloat(Entity_At(&pool, s[0]), WORLD_MEMBER_NEXT_THINK, 100.0f);
    Entity_SetFloat(Entity_At(&pool, s[1]), WORLD_MEMBER_NEXT_THINK, -1.0f);
    Entity_SetFloat(Entity_At(&pool, s[2]), WORLD_MEMBER_NEXT_THINK, 0.0f);
    runs = World_Tick(&world, 0.016f);
    st = World_Stats(&world);
    CHECKF(runs == 1, "think gate ran %d, want 1 (only the due entity)", runs);
    CHECKF(st != NULL && st->skippedNotDue == 2u, "skippedNotDue = %u",
           st ? st->skippedNotDue : 0u);
    /* Advance past the deadline: the gated entity becomes due. */
    runs = World_Tick(&world, 200.0f);
    CHECKF(runs == 2, "after the clock passed the deadline runs=%d, want 2", runs);
    World_SetThinkGate(&world, 0);
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 3, "gate off: runs=%d", runs);

    /* ClearScript unbinds one slot. */
    World_ResetStats(&world);
    CHECK(World_ClearScript(&world, s[0]) == WORLD_OK);
    CHECK(World_ScriptAt(&world, s[0]) != NULL && !World_ScriptAt(&world, s[0])->bound);
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "after ClearScript runs=%d, want 2", runs);
    CHECK(World_ClearScript(&world, -1) == WORLD_ERR_ARG);
}

/* ------------------------------------------------------------------------ */
/* 7. Per-frame counter: the caller-set entry runs once per World_Tick, and a  */
/*    faulting entity is isolated across many frames.                         */
/*                                                                            */
/* This is the per-frame contract the engine relies on (engine_frame.c drives  */
/* World_Tick from the entity-update phase). The retail per-frame entry is the */
/* message pump PC_RunEntityMessages; its handler dispatch is UNPINNED         */
/* (research/notes/analysis/pcode-messages.md §4 — the dispatch stub bytes are */
/* in the executable's .data, not the decomp export), so the port drives the   */
/* caller-set entry instead. A "queued message dispatches to its handler" test */
/* therefore cannot be written yet: there is no pinned message-id -> handler    */
/* map to assert against, and world.c deliberately does not fabricate a queue. */
/* ------------------------------------------------------------------------ */

static void test_counter_advances_across_frames(void)
{
    static EntityPool pool;
    static World      world;
    int      slots[4];
    int      i;
    int      frame;
    int      runs;
    int      badSlot;
    const WorldStats *st;
    Asm      a;

    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);

    for (i = 0; i < 4; i++) {
        slots[i] = Entity_Spawn(&pool, (float)i, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        CHECKF(slots[i] >= 0, "spawn %d failed", i);
    }
    badSlot = slots[3];

    /* Slots 0..2 increment their own health dword by 1 each frame; slot 3 aborts. */
    for (i = 0; i < 4; i++) {
        static uint8_t copy[4][64];
        size_t n;

        if (i == 3) {
            asm_abort(&a);
        } else {
            asm_bump_self_int(&a, 1, TEST_MEMBER);
        }
        n = a.len;
        memcpy(copy[i], a.code, n);
        CHECK(World_SetScript(&world, slots[i], copy[i], n, 0,
                              i == 3 ? "aborter" : "counter") == WORLD_OK);
        CHECK(Entity_GetInt(Entity_At(&pool, slots[i]), TEST_MEMBER) == 0);
    }

    for (frame = 1; frame <= 5; frame++) {
        runs = World_Tick(&world, 1.0f / 60.0f);
        CHECKF(runs == 4, "frame %d ran %d, want 4 (faulting entity must not stop the sweep)",
               frame, runs);
        for (i = 0; i < 3; i++) {
            int got = Entity_GetInt(Entity_At(&pool, slots[i]), TEST_MEMBER);
            CHECKF(got == frame, "slot %d counter = %d after frame %d, want %d",
                   slots[i], got, frame, frame);
        }
        /* The faulting entity never advances and never stops the others. */
        CHECKF(Entity_GetInt(Entity_At(&pool, badSlot), TEST_MEMBER) == 0,
               "faulting entity advanced its counter (should stay 0)");
        CHECKF(World_SlotFaults(&world, badSlot) == (uint32_t)frame,
               "faulting slot fault count = %u after frame %d",
               World_SlotFaults(&world, badSlot), frame);
        for (i = 0; i < 3; i++) {
            CHECKF(World_SlotFaults(&world, slots[i]) == 0u,
                   "clean slot %d carries a fault at frame %d", slots[i], frame);
        }
    }

    st = World_Stats(&world);
    CHECKF(st != NULL && st->ticks == 5u, "ticks = %u, want 5", st ? st->ticks : 0u);
    CHECKF(st != NULL && st->runs == 20u, "runs = %u, want 20 (4 per frame x 5)",
           st ? st->runs : 0u);
    CHECKF(st != NULL && st->faults == 5u, "faults = %u, want 5 (one per frame)",
           st ? st->faults : 0u);
    CHECKF(World_Time(&world) > 5.0f * (1.0f / 60.0f) - 0.001f,
           "clock did not advance across frames (%g)", (double)World_Time(&world));
}

/* ------------------------------------------------------------------------ */
/* 8. The pinned spawn-time service is a valid PER-FRAME entry: World_Tick    */
/*    re-runs the actortype service every frame, not only once.               */
/* ------------------------------------------------------------------------ */

static void test_spawn_service_ticks_each_frame(void)
{
    static EntityPool pool;
    static World      world;
    static ObjBuf     ob;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    int      s_counter, s_service;
    Asm      a;
    int      frame;

    memset(&ob, 0, sizeof ob);
    (void)build_world_object(&ob, NULL, NULL, NULL);
    if (Object_Load(ob.d, ob.n, &obj, &warn) != OBJECT_OK || obj == NULL) {
        CHECK(0, "object load failed in per-frame service test");
        return;
    }

    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    s_counter = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s_service = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

    /* One entity runs a per-frame counter; the other is bound to the synthetic
     * def_sprite service, whose entry writes a constant into its member. */
    {
        static uint8_t counter[64];
        size_t n;
        asm_bump_self_int(&a, 1, TEST_MEMBER);
        n = a.len; memcpy(counter, a.code, n);
        CHECK(World_SetScript(&world, s_counter, counter, n, 0, "counter") == WORLD_OK);
        CHECK(World_BindActorType(&world, s_service, "def_sprite") == WORLD_OK);
    }

    for (frame = 1; frame <= 4; frame++) {
        int runs = World_Tick(&world, 0.016f);
        CHECKF(runs == 2, "frame %d ran %d, want 2", frame, runs);
        CHECKF(Entity_GetInt(Entity_At(&pool, s_counter), TEST_MEMBER) == frame,
               "counter entity = %d at frame %d",
               Entity_GetInt(Entity_At(&pool, s_counter), TEST_MEMBER), frame);
        /* The service writes the same constant every frame; re-running it is a
         * no-op on the value but proves the entry is re-entered each tick. */
        CHECKF(Entity_GetInt(Entity_At(&pool, s_service), TEST_MEMBER) == SVC_WRITTEN_VALUE,
               "actortype service did not run at frame %d", frame);
    }
    CHECKF(World_FaultCount(&world) == 0u, "per-frame service faulted (%u)",
           World_FaultCount(&world));

    Object_Free(obj);
}

/* ------------------------------------------------------------------------ */
/* 9. The PINNED per-frame entry: entity+0x60 (member 24) runs each tick.     */
/*    This closes the per-entity behaviour loop — each frame, each entity runs */
/*    its own routine (analysis/pcode-dispatch.md: the pump runs               */
/*    `I_CALLD <entity+0x60>; I_END`). A zero +0x60 entity is skipped.         */
/* ------------------------------------------------------------------------ */

static void test_entity_script_routine_per_frame(void)
{
    static EntityPool pool;
    static World      world;
    static ObjBuf     ob;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    uint32_t          thinkAddr = 0, primAddr = 0;
    int      s_think0, s_think1, s_zero, s_prim;
    int      frame;
    int      runs;
    const WorldStats *st;

    PcodePrims_Reset();
    CHECK(PcodePrims_Register("tickcount", -1, 0, prim_tickcount) == PCODE_PRIM_OK);

    memset(&ob, 0, sizeof ob);
    (void)build_world_object(&ob, NULL, &thinkAddr, &primAddr);
    if (Object_Load(ob.d, ob.n, &obj, &warn) != OBJECT_OK || obj == NULL) {
        CHECK(0, "object load failed in entity+0x60 per-frame test");
        return;
    }
    /* The routines live in the object's code region; sanity-check the addresses. */
    CHECKF(thinkAddr >= OBJECT_HEADER_SIZE && primAddr > thinkAddr,
           "routine addresses out of order (think=%u prim=%u)", thinkAddr, primAddr);

    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    s_think0 = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s_think1 = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s_zero   = Entity_Spawn(&pool, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s_prim   = Entity_Spawn(&pool, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(s_think0 >= 0 && s_think1 >= 0 && s_zero >= 0 && s_prim >= 0);

    /* Deposit the routine pointer into member 24 (entity+0x60) — the spawn-time
     * establish step the engine performs in pcode (the writer is OPEN, so the
     * test sets it directly). Two entities run the bump routine, one runs the
     * prim routine, and one keeps +0x60 == 0 with no caller-set entry so it is
     * skipped. None has a caller-set entry: the entry comes ONLY from +0x60. */
    Entity_SetInt(Entity_At(&pool, s_think0), WORLD_MEMBER_SCRIPT_ROUTINE, (int32_t)thinkAddr);
    Entity_SetInt(Entity_At(&pool, s_think1), WORLD_MEMBER_SCRIPT_ROUTINE, (int32_t)thinkAddr);
    Entity_SetInt(Entity_At(&pool, s_prim),   WORLD_MEMBER_SCRIPT_ROUTINE, (int32_t)primAddr);
    /* s_zero keeps member 24 == 0. */

    CHECK(Entity_GetInt(Entity_At(&pool, s_think0), TEST_MEMBER) == 0);
    g_tick_calls = 0;

    for (frame = 1; frame <= 5; frame++) {
        runs = World_Tick(&world, 1.0f / 60.0f);
        /* Three entities have a +0x60 routine; the zero-+0x60 entity is skipped. */
        CHECKF(runs == 3, "frame %d ran %d, want 3 (zero-+0x60 entity skipped)", frame, runs);
        CHECKF(Entity_GetInt(Entity_At(&pool, s_think0), TEST_MEMBER) == frame,
               "think entity 0 member = %d at frame %d, want %d",
               Entity_GetInt(Entity_At(&pool, s_think0), TEST_MEMBER), frame, frame);
        CHECKF(Entity_GetInt(Entity_At(&pool, s_think1), TEST_MEMBER) == frame,
               "think entity 1 member = %d at frame %d, want %d",
               Entity_GetInt(Entity_At(&pool, s_think1), TEST_MEMBER), frame, frame);
        CHECKF(Entity_GetInt(Entity_At(&pool, s_zero), TEST_MEMBER) == 0,
               "zero-+0x60 entity ran at frame %d", frame);
        CHECKF(g_tick_calls == frame, "prim routine ran %d times at frame %d, want %d",
               g_tick_calls, frame, frame);
    }
    st = World_Stats(&world);
    CHECKF(st != NULL && st->faults == 0u, "entity+0x60 routines faulted (%u)",
           st ? st->faults : 0u);
    CHECKF(st != NULL && st->skippedNoScript == 5u,
           "zero-+0x60 entity not counted as skipped each frame (%u)",
           st ? st->skippedNoScript : 0u);
    CHECKF(st != NULL && st->runs == 15u, "runs = %u, want 15 (3 per frame x 5)",
           st ? st->runs : 0u);

    Object_Free(obj);
    PcodePrims_Reset();
}

/* ------------------------------------------------------------------------ */
/* 10. Fault isolation across entities via entity+0x60: an out-of-range        */
/*     routine pointer faults cleanly (no crash), is isolated to its own slot,  */
/*     and the other entities' routines still run each frame.                   */
/* ------------------------------------------------------------------------ */

static void test_entity_script_fault_isolation(void)
{
    static EntityPool pool;
    static World      world;
    static ObjBuf     ob;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    uint32_t          thinkAddr = 0;
    int      s_ok, s_bad, s_ok2;
    int      runs;
    const WorldStats *st;

    memset(&ob, 0, sizeof ob);
    (void)build_world_object(&ob, NULL, &thinkAddr, NULL);
    if (Object_Load(ob.d, ob.n, &obj, &warn) != OBJECT_OK || obj == NULL) {
        CHECK(0, "object load failed in +0x60 fault-isolation test");
        return;
    }

    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    s_ok  = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s_bad = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s_ok2 = Entity_Spawn(&pool, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);

    Entity_SetInt(Entity_At(&pool, s_ok),  WORLD_MEMBER_SCRIPT_ROUTINE, (int32_t)thinkAddr);
    /* An out-of-range routine pointer (far past the object's code region). The
     * driver must fault cleanly and isolate it to this slot. */
    Entity_SetInt(Entity_At(&pool, s_bad), WORLD_MEMBER_SCRIPT_ROUTINE, 0x7fffffff);
    Entity_SetInt(Entity_At(&pool, s_ok2), WORLD_MEMBER_SCRIPT_ROUTINE, (int32_t)thinkAddr);

    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "runs=%d, want 2 (the out-of-range entity is a fault, not a run)", runs);
    CHECKF(Entity_GetInt(Entity_At(&pool, s_ok),  TEST_MEMBER) == 1, "good entity 0 did not run");
    CHECKF(Entity_GetInt(Entity_At(&pool, s_ok2), TEST_MEMBER) == 1, "good entity 1 did not run");
    CHECKF(Entity_GetInt(Entity_At(&pool, s_bad), TEST_MEMBER) == 0, "faulting entity advanced");
    st = World_Stats(&world);
    CHECKF(st != NULL && st->faults == 1u, "expected 1 fault, got %u", st ? st->faults : 0u);
    CHECKF(World_SlotFaults(&world, s_bad) == 1u, "fault not attributed to the bad slot");
    CHECKF(World_SlotFaults(&world, s_ok) == 0u && World_SlotFaults(&world, s_ok2) == 0u,
           "clean slots carry a fault");
    CHECKF(st != NULL && st->lastFaultSlot == s_bad, "lastFaultSlot not the bad slot");

    /* The next tick still runs the good ones and re-faults the bad one. */
    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 2, "tick after a fault ran %d", runs);
    CHECKF(World_SlotFaults(&world, s_bad) == 2u, "second fault not counted");
    CHECKF(Entity_GetInt(Entity_At(&pool, s_ok), TEST_MEMBER) == 2,
           "good entity did not advance on the second tick");

    Object_Free(obj);
}

/* ------------------------------------------------------------------------ */
/* 11. A non-zero +0x60 with no object bound faults cleanly (the routine cannot */
/*     be resolved against any code region) and is isolated.                    */
/* ------------------------------------------------------------------------ */

static void test_entity_script_no_object_faults(void)
{
    static EntityPool pool;
    static World      world;
    int      slot;
    int      runs;
    const WorldStats *st;

    EntityPool_Init(&pool);
    World_Init(&world, &pool, NULL);          /* no object bound */
    slot = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    Entity_SetInt(Entity_At(&pool, slot), WORLD_MEMBER_SCRIPT_ROUTINE, (int32_t)OBJECT_HEADER_SIZE);

    runs = World_Tick(&world, 0.016f);
    CHECKF(runs == 0, "runs=%d, want 0 (no object to resolve +0x60 against)", runs);
    st = World_Stats(&world);
    CHECKF(st != NULL && st->faults == 1u, "expected 1 fault, got %u", st ? st->faults : 0u);
    CHECKF(World_SlotFaults(&world, slot) == 1u, "fault not attributed to the slot");
}

/* ------------------------------------------------------------------------ */
/* 12. The spawn-time service batch (World_SpawnServices).                     */
/*                                                                            */
/*    The spawn service is the writer of entity+0x60 (member 24): a real       */
/*    SCRIPTS.RPC constructor deposits its per-frame routine into member 24    */
/*    (disassembly of SCRIPTS.RPC shows 817 member-24 deposits across the      */
/*    services/routines; def_sprite writes 0 because a static prop has no      */
/*    think routine, while doors/platforms/level-scripts/items write 1+). This */
/*    test reproduces that with a synthetic object: an "establish" service     */
/*    deposits a think routine into member 24, and World_Tick then runs that   */
/*    routine every frame — the full spawn -> +0x60 -> per-frame loop. It also */
/*    proves fault isolation in the batch and that a member-24 deposit made    */
/*    BEFORE a later fault still counts.                                       */
/* ------------------------------------------------------------------------ */

/* Build an object with a think routine and three services:
 *   "establish"  -> PSHID thinkAddr; DPSI 24; RET 0   (sets entity+0x60, clean)
 *   "aborter"    -> ABORT                              (faults, member 24 stays 0)
 *   "latefault"  -> PSHID thinkAddr; DPSI 24; ABORT   (sets +0x60, THEN faults)
 * Returns the think routine's code address (the value deposited into member 24). */
static size_t build_spawn_object(ObjBuf *b, uint32_t *outThinkAddr)
{
    size_t   infoField;
    uint32_t thinkAddr, estAddr, abortAddr, lateAddr;
    uint32_t strName, infoOffset;

    memset(b, 0, sizeof *b);
    ob_str(b, OBJECT_MAGIC);
    ob_u32(b, OBJECT_MAJOR_REQUIRED);
    ob_u32(b, OBJECT_MINOR_PREFERRED);
    infoField = b->n;
    ob_u32(b, 0u);

    /* think routine: bump self TEST_MEMBER by 1 (the per-frame routine). */
    thinkAddr = (uint32_t)b->n;
    ob_u8(b, 0u);
    ob_u8(b, (uint8_t)I_EXSI);  ob_u8(b, (uint8_t)TEST_MEMBER);
    ob_u8(b, (uint8_t)I_PSHID); ob_u32(b, 1u);
    ob_u8(b, (uint8_t)I_ADD);
    ob_u8(b, (uint8_t)I_DPSI);  ob_u8(b, (uint8_t)TEST_MEMBER);
    ob_u8(b, (uint8_t)I_RET);   ob_u8(b, 0u);

    /* establish service: deposit the think routine into member 24, clean stop. */
    estAddr = (uint32_t)b->n;
    ob_u8(b, 0u);
    ob_u8(b, (uint8_t)I_PSHID); ob_u32(b, thinkAddr);
    ob_u8(b, (uint8_t)I_DPSI);  ob_u8(b, (uint8_t)WORLD_MEMBER_SCRIPT_ROUTINE);
    ob_u8(b, (uint8_t)I_RET);   ob_u8(b, 0u);

    /* aborter service: faults immediately, member 24 untouched. */
    abortAddr = (uint32_t)b->n;
    ob_u8(b, 0u);
    ob_u8(b, (uint8_t)I_ABORT);

    /* latefault service: sets member 24, THEN faults — the deposit must survive. */
    lateAddr = (uint32_t)b->n;
    ob_u8(b, 0u);
    ob_u8(b, (uint8_t)I_PSHID); ob_u32(b, thinkAddr);
    ob_u8(b, (uint8_t)I_DPSI);  ob_u8(b, (uint8_t)WORLD_MEMBER_SCRIPT_ROUTINE);
    ob_u8(b, (uint8_t)I_ABORT);

    strName = (uint32_t)b->n;
    ob_str(b, "spawn.s");

    infoOffset = (uint32_t)b->n;
    ob_patch32(b, infoField, infoOffset);

    ob_u32(b, 3u);
    ob_str(b, "establish"); ob_u32(b, estAddr);   ob_u16(b, 0u);
    ob_str(b, "aborter");   ob_u32(b, abortAddr); ob_u16(b, 0u);
    ob_str(b, "latefault"); ob_u32(b, lateAddr);  ob_u16(b, 0u);

    ob_u32(b, 0u);                                /* routines */
    ob_u32(b, 0u);                                /* prims */
    ob_u32(b, 0u);                                /* nats */
    ob_u32(b, OBJECT_ENTITY_SIZE_ENGINE);         /* entsize 444 */
    ob_u32(b, 4u);                                /* globals */
    ob_u32(b, 1u);                                /* strings */
    ob_u32(b, strName);

    if (outThinkAddr != NULL) {
        *outThinkAddr = thinkAddr;
    }
    return b->n;
}

static void test_spawn_service_batch(void)
{
    static EntityPool pool;
    static World      world;
    static ObjBuf     ob;
    PcodeObject      *obj = NULL;
    ObjectWarnings    warn;
    uint32_t          thinkAddr = 0;
    int      s0, s1, s2, s3;
    int      slots[4];
    const char *types[4];
    WorldSpawnStats  sp;
    const WorldStats *st;
    int      frame;
    int      runs;

    memset(&ob, 0, sizeof ob);
    (void)build_spawn_object(&ob, &thinkAddr);
    if (Object_Load(ob.d, ob.n, &obj, &warn) != OBJECT_OK || obj == NULL) {
        CHECK(0, "object load failed in spawn-batch test");
        return;
    }

    EntityPool_Init(&pool);
    World_Init(&world, &pool, obj);
    s0 = Entity_Spawn(&pool, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s1 = Entity_Spawn(&pool, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s2 = Entity_Spawn(&pool, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    s3 = Entity_Spawn(&pool, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(s0 >= 0 && s1 >= 0 && s2 >= 0 && s3 >= 0);

    slots[0] = s0; slots[1] = s1; slots[2] = s2; slots[3] = s3;
    types[0] = "establish";   /* sets +0x60, clean */
    types[1] = "establish";   /* sets +0x60, clean */
    types[2] = "aborter";     /* faults, +0x60 stays 0 */
    types[3] = "latefault";   /* sets +0x60, then faults */

    memset(&sp, 0xAA, sizeof sp);
    CHECKF(World_SpawnServices(&world, slots, types, 4, &sp) == WORLD_OK,
           "World_SpawnServices rejected");
    CHECKF(sp.attempted == 4u, "attempted=%u", sp.attempted);
    CHECKF(sp.servicesFound == 4u, "servicesFound=%u, want 4", sp.servicesFound);
    CHECKF(sp.ran == 4u, "ran=%u, want 4", sp.ran);
    CHECKF(sp.notFound == 0u, "notFound=%u, want 0", sp.notFound);
    CHECKF(sp.skippedNotLive == 0u, "skippedNotLive=%u", sp.skippedNotLive);
    CHECKF(sp.faults == 2u, "faults=%u, want 2 (aborter + latefault)", sp.faults);
    /* establish x2 + latefault all end with member 24 > 0; aborter does not. */
    CHECKF(sp.member24Set == 3u, "member24Set=%u, want 3", sp.member24Set);
    CHECKF(sp.destroyedDuringRun == 0u, "destroyedDuringRun=%u", sp.destroyedDuringRun);
    CHECKF(sp.lastFaultSlot == s2 || sp.lastFaultSlot == s3,
           "lastFaultSlot=%d not a faulting slot", sp.lastFaultSlot);

    /* The deposits landed: establish + latefault carry the think routine. */
    CHECKF(Entity_GetInt(Entity_At(&pool, s0), WORLD_MEMBER_SCRIPT_ROUTINE) == (int32_t)thinkAddr,
           "establish did not deposit entity+0x60");
    CHECKF(Entity_GetInt(Entity_At(&pool, s3), WORLD_MEMBER_SCRIPT_ROUTINE) == (int32_t)thinkAddr,
           "latefault's +0x60 deposit did not survive its fault");
    CHECKF(Entity_GetInt(Entity_At(&pool, s2), WORLD_MEMBER_SCRIPT_ROUTINE) == 0,
           "aborter must not have set +0x60");

    /* Faults were folded into the shared stats too. */
    st = World_Stats(&world);
    CHECKF(st != NULL && st->faults == 2u, "shared stats faults=%u, want 2",
           st ? st->faults : 0u);
    CHECKF(World_SlotFaults(&world, s2) == 1u && World_SlotFaults(&world, s3) == 1u,
           "spawn faults not attributed to their own slots");

    /* Now the loop the whole thing exists for: World_Tick runs each entity's
     * +0x60 routine every frame. establish + latefault bump TEST_MEMBER; the
     * aborter (member 24 == 0) falls back to its bound service and faults again. */
    World_ResetStats(&world);
    for (frame = 1; frame <= 3; frame++) {
        runs = World_Tick(&world, 1.0f / 60.0f);
        /* 3 entities run via +0x60, the aborter runs via its caller-set fallback. */
        CHECKF(runs == 4, "frame %d ran %d, want 4", frame, runs);
        CHECKF(Entity_GetInt(Entity_At(&pool, s0), TEST_MEMBER) == frame,
               "establish entity 0 think ran %d times at frame %d",
               Entity_GetInt(Entity_At(&pool, s0), TEST_MEMBER), frame);
        CHECKF(Entity_GetInt(Entity_At(&pool, s1), TEST_MEMBER) == frame,
               "establish entity 1 think ran %d times at frame %d",
               Entity_GetInt(Entity_At(&pool, s1), TEST_MEMBER), frame);
        CHECKF(Entity_GetInt(Entity_At(&pool, s3), TEST_MEMBER) == frame,
               "latefault entity think ran %d times at frame %d",
               Entity_GetInt(Entity_At(&pool, s3), TEST_MEMBER), frame);
        CHECKF(Entity_GetInt(Entity_At(&pool, s2), TEST_MEMBER) == 0,
               "aborter entity advanced its think counter (should stay 0)");
        CHECKF(World_SlotFaults(&world, s2) == (uint32_t)frame,
               "aborter fault count = %u at frame %d", World_SlotFaults(&world, s2), frame);
    }
    st = World_Stats(&world);
    CHECKF(st != NULL && st->faults == 3u, "tick faults=%u, want 3 (aborter per frame)",
           st ? st->faults : 0u);

    /* Argument validation: NULL args reject, count 0 is a no-op. */
    CHECK(World_SpawnServices(NULL, slots, types, 4, &sp) == WORLD_ERR_ARG);
    CHECK(World_SpawnServices(&world, NULL, types, 4, &sp) == WORLD_ERR_ARG);
    CHECK(World_SpawnServices(&world, slots, NULL, 4, &sp) == WORLD_ERR_ARG);
    CHECKF(World_SpawnServices(&world, slots, types, 0, &sp) == WORLD_OK && sp.attempted == 0u,
           "count 0 must be a no-op");

    Object_Free(obj);
}

/* ------------------------------------------------------------------------ */

int main(void)
{
    test_per_entity_self_binding();
    test_fault_isolation();
    test_no_stack_bleed_globals_persist();
    test_prims();
    test_bind_actor_type();
    test_knobs_and_validation();
    test_counter_advances_across_frames();
    test_spawn_service_ticks_each_frame();
    test_entity_script_routine_per_frame();
    test_entity_script_fault_isolation();
    test_entity_script_no_object_faults();
    test_spawn_service_batch();

    printf("world_selftest: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
