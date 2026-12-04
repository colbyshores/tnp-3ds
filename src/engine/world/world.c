/*
 * world.c — the runtime tick driver: one pcode run per live entity per frame.
 * Phase 3, C11. See world.h for the evidence behind the binding and the port
 * decisions; this file implements exactly that and nothing else.
 *
 * WHAT WOULD PIN THE RETAIL PER-FRAME ENTRY (the open item, restated where the
 * next reader looks for it). The spawn-time binding is pinned and implemented
 * (World_BindActorType). The per-frame entry is not, because retail's per-frame
 * entry is the entity message pump, not the actor's service:
 *
 *   1. The message-queue record layout. Records are 0x18 bytes in a pool at
 *      DAT_0052b5d8 (link field at +0x14, -1 = end), the per-entity head is
 *      entity+0x120 with bit 15 selecting a different list, and the per-entity
 *      cursor is the int16 pair at +0x1ac/+0x1ae (decomp:82322-82345). Recovering
 *      this makes `World_PostMessage` possible and is open question 6 of
 *      analysis/actor-entity.md.
 *   2. The dispatch stub at DAT_005154f8, entered as PC_Interpret(&DAT_005154f8, 0)
 *      when the entity has no suspended coroutine (decomp:82372). It is a handful
 *      of bytes of engine-resident pcode that reads the message id from
 *      DAT_006d494c and its four args from DAT_006d49cc/98c/a4c/a0c. Disassembling
 *      it gives the real per-message entryPc.
 *   3. The PCsav resume record at entity+0x1b0: 0x810 bytes, {savedPc, frameBase,
 *      0x101 dwords exec stack, 0x101 dwords value stack} as read at
 *      decomp:82375-82390. Together with I_SUS/I_DLY in vm.c (currently stopped
 *      with PCVM_SUSPEND) this is the coroutine think model.
 *
 * Until then the driver runs a caller-set entryPc, which is what World_SetScript
 * provides and what the tests exercise.
 */
#include "world.h"

#include <string.h>   /* memset, strcmp — both on src/engine's boundary allowlist */

/* vm.c exports this and vm.h does not declare it (vm.c:479 says a caller that
 * wants it declares it itself, which is what vm_selftest.c does too). Used only
 * to name the step-cap fault without duplicating its numeric code. */
extern const char *PcodeVm_FaultText(int fault);

/* vm.c's own name for the step-cap fault; PCVM_* is vm.c-internal. */
#define WORLD_FAULT_STEP_LIMIT_TEXT "step-limit"

static const char *const world_result_text[] = {
    "ok",
    "bad-argument",
    "no-object-bound",
    "script-not-found"
};

const char *World_StatusText(world_result r)
{
    int i = (int)r;

    if (i < 0) {
        i = -i;
    }
    if (i < 0 || (size_t)i >= sizeof world_result_text / sizeof world_result_text[0]) {
        return "unknown";
    }
    return world_result_text[i];
}

/* ------------------------------------------------------------------ */
/* Per-entity VM reset (PD-W1)                                         */
/* ------------------------------------------------------------------ */

/*
 * Clear exactly the state that belongs to ONE script run and nothing more.
 *
 * PcodeVm_Execute resets the fault code and the entry frame (vm.c:1393-1408) but
 * deliberately does NOT clear the value stack, the locals window or the call
 * frames — a CALL/RET inside one run relies on them, and the retail interpreter
 * likewise enters with an SP its caller set rather than a zeroed machine. So the
 * driver does what PC_CallScriptFunction does at its own entry
 * (DAT_006d4924[0x100] = 0, exec SP from the routine header, decomp:82176-82179):
 * it zeroes the value stack pointer and the locals window, and re-arms the entry
 * frame.
 *
 * globals[] and nats[] are NOT touched. They are the loaded object's module state
 * — the retail Globals namespace and the per-object Nats table (DAT_0052e5f0)
 * persist across entities and frames — so clearing them per entity would give
 * every entity a private copy of shared script state. That is the whole
 * justification for one VM per tick instead of one per entity (PD-W1).
 */
static void vm_begin_entity(PcodeVm *vm, void *selfEntity)
{
    vm->sp         = 0;
    vm->fault      = 0;
    vm->frameDepth = 1;
    vm->localsBase = 0;
    vm->localCount = 0;      /* entry frame: VM default window (PD-W3) */
    memset(vm->locals, 0, sizeof vm->locals);
    PcodeVm_SetSelfEntity(vm, selfEntity);
}

/* ------------------------------------------------------------------ */
/* Init / binding                                                      */
/* ------------------------------------------------------------------ */

void World_Init(World *world, EntityPool *pool, const PcodeObject *object)
{
    int i;

    if (world == NULL) {
        return;
    }
    memset(world, 0, sizeof *world);
    world->pool   = pool;
    world->object = object;
    world->budget = 0;       /* unlimited */
    world->stats.lastFaultSlot = -1;   /* no fault has happened yet */
    if (object != NULL) {
        PcodeVm_BindObject(&world->vm, object);
    }
    for (i = 0; i < WORLD_MAX_SCRIPTS; i++) {
        world->scripts[i].bound = 0;
    }
}

void World_SetObject(World *world, const PcodeObject *object)
{
    if (world == NULL) {
        return;
    }
    world->object = object;
    PcodeVm_BindObject(&world->vm, object);
}

int World_SetScript(World *world, int slot,
                    const uint8_t *code, size_t len, size_t entryPc,
                    const char *label)
{
    WorldScript *s;

    if (world == NULL || slot < 0 || slot >= WORLD_MAX_SCRIPTS) {
        return WORLD_ERR_ARG;
    }
    if (code == NULL || len == 0 || entryPc >= len) {
        /* Same rejection the VM itself would make (PCVM_PC_OOB), caught here so a
         * bad binding is reported at bind time instead of as a tick fault. */
        return WORLD_ERR_ARG;
    }
    s = &world->scripts[slot];
    s->code    = code;
    s->len     = len;
    s->entryPc = entryPc;
    s->bound   = 1;
    s->label   = label;
    return WORLD_OK;
}

int World_ClearScript(World *world, int slot)
{
    if (world == NULL || slot < 0 || slot >= WORLD_MAX_SCRIPTS) {
        return WORLD_ERR_ARG;
    }
    memset(&world->scripts[slot], 0, sizeof world->scripts[slot]);
    return WORLD_OK;
}

/*
 * Pin a slot from an ObjectEntry's codeAddr, reproducing the retail entry rule:
 * PC_Interpret is entered at codeAddr + 1 (decomp:82180), the +1 skipping the
 * routine's 1-byte locals reserve, which the engine turns into the entry exec SP
 * (PD-W3: the port's VM cannot take that count yet).
 *
 * The code window is the object's whole code region, not the routine's extent:
 * retail code addresses are object-base-relative and a routine may branch
 * anywhere in the object, so clipping the window to one routine would turn a
 * legal intra-object branch into PCVM_JUMP_TARGET_OOB.
 */
static int world_bind_entry(World *world, int slot, const ObjectEntry *entry,
                            const char *label)
{
    const uint8_t *p;
    size_t         avail = 0;
    size_t         entryPc;

    if (entry == NULL) {
        return WORLD_ERR_NOTFOUND;
    }
    p = Object_CodeAt(world->object, entry->codeAddr, &avail);
    if (p == NULL || avail == 0) {
        return WORLD_ERR_NOTFOUND;
    }
    entryPc = (size_t)(p - world->object->code) + 1u;
    if (entryPc >= world->object->codeSize) {
        return WORLD_ERR_NOTFOUND;   /* no room for even one instruction */
    }
    return World_SetScript(world, slot, world->object->code,
                           world->object->codeSize, entryPc, label);
}

int World_BindActorType(World *world, int slot, const char *actortype)
{
    const ObjectEntry *svc;

    if (world == NULL || slot < 0 || slot >= WORLD_MAX_SCRIPTS || actortype == NULL) {
        return WORLD_ERR_ARG;
    }
    if (world->object == NULL) {
        return WORLD_ERR_NOOBJ;
    }
    /* Object_FindService is the case-insensitive first-match scan that
     * PC_CallScriptFunction's __strcmpi loop over PC_Services performs. */
    svc = Object_FindService(world->object, actortype);
    return world_bind_entry(world, slot, svc, actortype);
}

int World_BindRoutine(World *world, int slot, const char *routineName)
{
    const ObjectEntry *rt;

    if (world == NULL || slot < 0 || slot >= WORLD_MAX_SCRIPTS || routineName == NULL) {
        return WORLD_ERR_ARG;
    }
    if (world->object == NULL) {
        return WORLD_ERR_NOOBJ;
    }
    rt = Object_FindRoutine(world->object, routineName);
    return world_bind_entry(world, slot, rt, routineName);
}

const WorldScript *World_ScriptAt(const World *world, int slot)
{
    if (world == NULL || slot < 0 || slot >= WORLD_MAX_SCRIPTS) {
        return NULL;
    }
    return &world->scripts[slot];
}

/* ------------------------------------------------------------------ */
/* Tick                                                                */
/* ------------------------------------------------------------------ */

static int world_fault_is_step_limit(int rc)
{
    const char *text;

    if (rc == 0) {
        return 0;
    }
    text = PcodeVm_FaultText(rc);
    return (text != NULL && strcmp(text, WORLD_FAULT_STEP_LIMIT_TEXT) == 0) ? 1 : 0;
}

/* PD-W4: retail's rule, verbatim — a negative think means stopped, and a think
 * still in the future is not due (decomp:82350-82359). */
static int world_entity_is_due(const World *world, const Entity *e)
{
    float think;

    if (!world->thinkGate) {
        return 1;
    }
    think = Entity_GetFloat(e, WORLD_MEMBER_NEXT_THINK);
    if (think < 0.0f) {
        return 0;
    }
    if (world->time < think) {
        return 0;
    }
    return 1;
}

int World_Tick(World *world, float dt)
{
    int      slot;
    int      runs = 0;

    if (world == NULL || world->pool == NULL) {
        return WORLD_ERR_ARG;
    }

    world->time += dt;
    world->stats.ticks++;

    for (slot = 0; slot < WORLD_MAX_SCRIPTS; slot++) {
        const WorldScript *s   = &world->scripts[slot];
        Entity            *e;
        int                rc;

        /* The same liveness test Actor_TickEntities applies to every slot. */
        if (!Entity_IsLive(world->pool, slot)) {
            continue;
        }
        if (!s->bound) {
            world->stats.skippedNoScript++;
            continue;
        }
        if (world->budget != 0u && (uint32_t)runs >= world->budget) {
            world->stats.skippedBudget++;
            continue;
        }
        e = Entity_At(world->pool, slot);
        if (e == NULL) {
            continue;
        }
        if (!world_entity_is_due(world, e)) {
            world->stats.skippedNotDue++;
            continue;
        }

        vm_begin_entity(&world->vm, Entity_VMSelf(world->pool, slot));
        rc = PcodeVm_Execute(&world->vm, s->code, s->len, s->entryPc);
        runs++;
        world->stats.runs++;

        if (rc != 0) {
            /* Fault isolation: record it and move on. Nothing here can stop the
             * loop, and the VM has already unwound its own state. */
            world->stats.faults++;
            world->slotFaults[slot]++;
            world->stats.lastFault     = rc;
            world->stats.lastFaultSlot = slot;
            if (world_fault_is_step_limit(rc)) {
                world->stats.stepLimitFaults++;
            }
        }

        /* A script may remove its own entity (retail re-tests the in-use bit the
         * same way after every run, decomp:82397). */
        if (!Entity_IsLive(world->pool, slot)) {
            world->stats.destroyedDuringRun++;
        }
    }

    return runs;
}

int World_RunActorType(World *world, int slot, const char *actortype)
{
    int         rc;
    const WorldScript *s;

    if (world == NULL || world->pool == NULL) {
        return WORLD_ERR_ARG;
    }
    rc = World_BindActorType(world, slot, actortype);
    if (rc != WORLD_OK) {
        return rc;
    }
    if (!Entity_IsLive(world->pool, slot)) {
        return WORLD_ERR_ARG;
    }
    s = &world->scripts[slot];
    vm_begin_entity(&world->vm, Entity_VMSelf(world->pool, slot));
    rc = PcodeVm_Execute(&world->vm, s->code, s->len, s->entryPc);
    world->stats.runs++;
    if (rc != 0) {
        world->stats.faults++;
        world->slotFaults[slot]++;
        world->stats.lastFault     = rc;
        world->stats.lastFaultSlot = slot;
        if (world_fault_is_step_limit(rc)) {
            world->stats.stepLimitFaults++;
        }
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/* Knobs and reporting                                                 */
/* ------------------------------------------------------------------ */

float World_Time(const World *world)
{
    return (world == NULL) ? 0.0f : world->time;
}

void World_SetThinkGate(World *world, int enabled)
{
    if (world != NULL) {
        world->thinkGate = enabled ? 1 : 0;
    }
}

int World_ThinkGate(const World *world)
{
    return (world == NULL) ? 0 : world->thinkGate;
}

void World_SetEntityBudget(World *world, uint32_t maxRunsPerTick)
{
    if (world != NULL) {
        world->budget = maxRunsPerTick;
    }
}

uint32_t World_EntityBudget(const World *world)
{
    return (world == NULL) ? 0u : world->budget;
}

const WorldStats *World_Stats(const World *world)
{
    return (world == NULL) ? NULL : &world->stats;
}

uint32_t World_FaultCount(const World *world)
{
    return (world == NULL) ? 0u : world->stats.faults;
}

uint32_t World_SlotFaults(const World *world, int slot)
{
    if (world == NULL || slot < 0 || slot >= WORLD_MAX_SCRIPTS) {
        return 0u;
    }
    return world->slotFaults[slot];
}

void World_ResetStats(World *world)
{
    int i;

    if (world == NULL) {
        return;
    }
    memset(&world->stats, 0, sizeof world->stats);
    world->stats.lastFaultSlot = -1;
    for (i = 0; i < WORLD_MAX_SCRIPTS; i++) {
        world->slotFaults[i] = 0u;
    }
}
