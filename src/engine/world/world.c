/*
 * world.c — the runtime tick driver: one pcode run per live entity per frame.
 * Phase 3, C11. See world.h for the evidence behind the binding and the port
 * decisions; this file implements exactly that and nothing else.
 *
 * THE PER-FRAME ENTRY (PD-W6). The dispatch hop that pcode-messages.md §4 left
 * OPEN is closed by analysis/pcode-dispatch.md: the engine's per-frame entry is
 * the entity's own routine pointer `entity+0x60` (member 24), which the message
 * pump patches into the dispatch stub's I_CALLD operand and runs as
 * `I_CALLD <entity+0x60>; I_END` (decomp:82361, 82372). So World_Tick reads
 * member 24 per live entity and, when it is `> 0` (the retail gate, decomp:1394),
 * resolves it against the bound object's code region and runs it. That is the
 * behaviour loop this closes: each frame, each entity runs its own script routine.
 *
 * What is still OPEN and therefore NOT implemented here (recorded, not invented):
 *   1. The WRITER of `entity+0x60` is the spawn service itself: the actortype
 *      service deposits its per-frame routine into member 24 (a pcode member-24
 *      deposit). World_SpawnServices runs those services and observes the result
 *      (36/258 entities on MAPS\COMPANY.VBM end with +0x60 > 0; def_sprite sets
 *      none). A zero member 24 still falls back to the caller-set entry
 *      (World_SetScript / World_BindActorType) rather than skipping, and a slot
 *      with neither is skipped — the fallback covers entities whose service sets
 *      no routine (and the not-yet-registered-prim faults that stop some services
 *      before they deposit).
 *   2. The ARG-GLOBAL slot mapping. The Amsg id and its four args are engine
 *      `.data` globals DAT_006d494c/9cc/98c/a4c/a0c (decomp:82364-82368); the
 *      object's Globals table is a bare count (object.h), so there is no pinned
 *      index into the VM's globals[] for them. world_load_arg_globals runs with
 *      the current globals and documents the gap rather than inventing indices.
 *   3. The message QUEUE (0x18-byte records in the DAT_0052b5d8 pool, the
 *      +0x1ac/+0x1ae cursors) and the PCsav coroutine resume at +0x1b0 (with
 *      I_SUS/I_DLY, which vm.c stops with PCVM_SUSPEND). The driver runs the
 *      per-frame routine directly rather than draining a queue.
 */
#include "world.h"

#include <string.h>   /* memset, strcmp — both on src/engine's boundary allowlist */

/* vm.c exports this and vm.h does not declare it (vm.c:479 says a caller that
 * wants it declares it itself, which is what vm_selftest.c does too). Used only
 * to name the step-cap fault without duplicating its numeric code. */
extern const char *PcodeVm_FaultText(int fault);

/* vm.c's own name for the step-cap fault; PCVM_* is vm.c-internal. */
#define WORLD_FAULT_STEP_LIMIT_TEXT "step-limit"

/*
 * Driver-detected fault code for an entity whose +0x60 is non-zero but does not
 * resolve to a valid code offset (no object bound, or the address lies outside
 * the object's code region). Recorded in stats.lastFault alongside the VM's own
 * codes. It is negative so it cannot collide with a non-negative PCVM_* code, and
 * PcodeVm_FaultText names any code it does not know "unknown-fault" rather than
 * crashing, so passing it through the step-limit probe is safe.
 */
#define WORLD_FAULT_ENTRY_RANGE (-1000)

static const char *const world_result_text[] = {
    "ok",
    "bad-argument",
    "no-object-bound",
    "script-not-found",
    "no-collision-grid"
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
static void vm_begin_entity(PcodeVm *vm, void *poolBase, int slot)
{
    vm->sp         = 0;
    vm->fault      = 0;
    vm->frameDepth = 1;
    vm->localsBase = 0;
    vm->localCount = 0;      /* entry frame: VM default window (PD-W3) */
    memset(vm->locals, 0, sizeof vm->locals);
    PcodeVm_SetSelf(vm, poolBase, slot);   /* index convention: self = slot */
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
 * Resolve an object-relative code address to a VM entry, applying the pinned
 * entry rule "enter at codeAddr + 1" (PC_Interpret is entered at codeAddr + 1,
 * decomp:82180; the +1 skips the routine's 1-byte locals reserve, which the
 * engine turns into the entry exec SP — PD-W3: the port's VM cannot take that
 * count yet). The code window is the object's WHOLE code region, not the
 * routine's extent: retail code addresses are object-base-relative and a routine
 * may branch anywhere in the object, so clipping the window to one routine would
 * turn a legal intra-object branch into PCVM_JUMP_TARGET_OOB.
 *
 * This is the single resolution seam shared by the spawn-time service binding
 * (world_bind_entry) and the per-frame entity+0x60 dispatch (World_Tick, PD-W6):
 * both hold an object-relative code pointer and must enter the VM the same way.
 *
 * Returns 1 and fills outCode/outLen/outEntryPc on success, or 0 when the
 * address is not a valid code offset — no object bound, or Object_CodeAt rejects
 * it (outside [OBJECT_HEADER_SIZE, stringHeap), or no room for one instruction).
 * A 0 return is the caller's signal to fault cleanly, never to dereference.
 */
static int world_resolve_entry(const World *world, uint32_t codeAddr,
                               const uint8_t **outCode, size_t *outLen,
                               size_t *outEntryPc)
{
    const uint8_t *p;
    size_t         avail = 0;
    size_t         entryPc;

    if (world->object == NULL) {
        return 0;
    }
    p = Object_CodeAt(world->object, codeAddr, &avail);
    if (p == NULL || avail == 0) {
        return 0;
    }
    entryPc = (size_t)(p - world->object->code) + 1u;
    if (entryPc >= world->object->codeSize) {
        return 0;   /* no room for even one instruction */
    }
    *outCode    = world->object->code;
    *outLen     = world->object->codeSize;
    *outEntryPc = entryPc;
    return 1;
}

/*
 * Pin a slot from an ObjectEntry's codeAddr, reproducing the retail entry rule
 * via world_resolve_entry (codeAddr + 1, whole object code region as the window).
 */
static int world_bind_entry(World *world, int slot, const ObjectEntry *entry,
                            const char *label)
{
    const uint8_t *code;
    size_t         len;
    size_t         entryPc;

    if (entry == NULL) {
        return WORLD_ERR_NOTFOUND;
    }
    if (!world_resolve_entry(world, entry->codeAddr, &code, &len, &entryPc)) {
        return WORLD_ERR_NOTFOUND;
    }
    return World_SetScript(world, slot, code, len, entryPc, label);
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

/* Record one fault against a slot and keep sweeping. `rc` is the VM's own return
 * code (a non-negative PCVM_* value) or WORLD_FAULT_ENTRY_RANGE for a driver-
 * detected entry fault. The step-cap sub-count is probed only for VM codes. */
static void world_record_fault(World *world, int slot, int rc)
{
    world->stats.faults++;
    world->slotFaults[slot]++;
    world->stats.lastFault     = rc;
    world->stats.lastFaultSlot = slot;
    if (rc > 0 && world_fault_is_step_limit(rc)) {
        world->stats.stepLimitFaults++;
    }
}

/*
 * PD-W6 — the Amsg arg globals are an OPEN gap, deliberately NOT loaded.
 *
 * In retail the per-frame routine reads the message id and its four args from
 * five engine globals (DAT_006d494c = id, DAT_006d49cc/98c/a4c/a0c = args 1..4),
 * which the pump fills from the queued record before each run
 * (decomp:82364-82368). Those are absolute `.data` addresses in the executable,
 * NOT indices into the VM's globals[] array. The VM's globals[] is indexed by the
 * one-byte variable operand in the bytecode, whose meaning is the loaded object's
 * Globals table — and that table is a bare COUNT with no names or addresses
 * (object.h: "Global (nothing — the table is a count)"). There is therefore no
 * pinned mapping from DAT_006d494c to a globals[] slot, and inventing one would
 * be fabrication. So the per-frame routines run against whatever the VM's globals
 * already hold (module state, PD-W1) and this seam is left empty on purpose.
 *
 * Pinning it needs the SCRIPTS.RPC Globals table resolved to names/addresses (a
 * pcode-lane item); only then could the driver store the Amsg id/args into the
 * matching globals[] slots here before each run.
 */
static void world_load_arg_globals(const World *world, const Entity *e)
{
    (void)world;
    (void)e;
}

/*
 * The per-entity script step (the body of the old World_Tick loop). It returns
 * rather than `continue`-ing the caller's loop so the caller can still run the
 * motion step for a slot whose script was skipped or faulted — physics is
 * independent of whether an entity has a think routine. `*runs` is bumped for
 * every run started.
 */
static void world_tick_script(World *world, int slot, Entity *e, int *runs)
{
    const WorldScript *s = &world->scripts[slot];
    int                codePtr;
    int                fromEntity;   /* 1 when the entry came from entity+0x60 */
    const uint8_t     *code;
    size_t             len;
    size_t             entryPc;
    int                rc;

    /*
     * Resolve the per-frame entry (PD-W6). entity+0x60 (member 24) is the pinned
     * per-frame routine pointer and the retail gate is `0 < +0x60` (decomp:1394):
     * a non-zero value is the entity's own routine. A zero (or negative) value
     * falls back to the slot's caller-set entry, which stands in until the +0x60
     * writer (spawn/establish deposit) is pinned; a slot with neither is skipped
     * and counted.
     */
    codePtr    = Entity_GetInt(e, WORLD_MEMBER_SCRIPT_ROUTINE);
    fromEntity = (codePtr > 0);
    if (!fromEntity && !s->bound) {
        world->stats.skippedNoScript++;
        return;
    }

    if (world->budget != 0u && (uint32_t)*runs >= world->budget) {
        world->stats.skippedBudget++;
        return;
    }
    if (!world_entity_is_due(world, e)) {
        world->stats.skippedNotDue++;
        return;
    }

    if (fromEntity) {
        /* Resolve the entity's routine against the bound object's code region
         * (the VM is bound to that same object). An address outside the code
         * region — or no object bound — is a clean per-slot fault, never a
         * crash, and the sweep continues with the next entity. */
        if (!world_resolve_entry(world, (uint32_t)codePtr, &code, &len, &entryPc)) {
            world_record_fault(world, slot, WORLD_FAULT_ENTRY_RANGE);
            return;
        }
    } else {
        code    = s->code;
        len     = s->len;
        entryPc = s->entryPc;
    }

    vm_begin_entity(&world->vm, Entity_VMSelf(world->pool, 0), slot);
    world_load_arg_globals(world, e);
    rc = PcodeVm_Execute(&world->vm, code, len, entryPc);
    (*runs)++;
    world->stats.runs++;

    if (rc != 0) {
        /* Fault isolation: record it and move on. Nothing here can stop the
         * loop, and the VM has already unwound its own state. */
        world_record_fault(world, slot, rc);
    }

    /* A script may remove its own entity (retail re-tests the in-use bit the
     * same way after every run, decomp:82397). */
    if (!Entity_IsLive(world->pool, slot)) {
        world->stats.destroyedDuringRun++;
    }
}

int World_Tick(World *world, float dt)
{
    int slot;
    int runs = 0;

    if (world == NULL || world->pool == NULL) {
        return WORLD_ERR_ARG;
    }

    world->time += dt;
    world->stats.ticks++;

    for (slot = 0; slot < WORLD_MAX_SCRIPTS; slot++) {
        Entity *e;

        /* The same liveness test Actor_TickEntities applies to every slot. */
        if (!Entity_IsLive(world->pool, slot)) {
            continue;
        }
        e = Entity_At(world->pool, slot);
        if (e == NULL) {
            continue;
        }

        /* 1. the per-frame script step (may be skipped or fault; never skips 2). */
        world_tick_script(world, slot, e, &runs);

        /* 2. mover motion (C11). The hook is NULL unless World_SetMotion installed
         * it, so world.c never names a Phys_* symbol. A script may have destroyed
         * its own entity above; re-check liveness before moving it. */
        if (world->motionFn != NULL && Entity_IsLive(world->pool, slot)) {
            world->motionFn(world, e, slot, dt);
        }
    }

    return runs;
}

/*
 * Run one already-bound slot's entry once and fold the result into the shared
 * stats. This is the single run seam: World_RunActorType (one actor) and
 * World_SpawnServices (a batch) both enter the VM the same way — reset transient
 * state, bind the slot's 444 bytes as self, Execute — so a spawn-time run and a
 * tick run are indistinguishable to the VM. The caller has already checked the
 * slot is live and bound.
 */
static int world_run_bound(World *world, int slot)
{
    const WorldScript *s = &world->scripts[slot];
    int                rc;

    vm_begin_entity(&world->vm, Entity_VMSelf(world->pool, 0), slot);
    rc = PcodeVm_Execute(&world->vm, s->code, s->len, s->entryPc);
    world->stats.runs++;
    if (rc != 0) {
        world_record_fault(world, slot, rc);
    }
    return rc;
}

int World_RunActorType(World *world, int slot, const char *actortype)
{
    int rc;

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
    return world_run_bound(world, slot);
}

int World_SpawnServices(World *world, const int *slots,
                        const char *const *actortypes, int count,
                        WorldSpawnStats *outStats)
{
    WorldSpawnStats local;
    int             i;

    if (world == NULL || world->pool == NULL || slots == NULL || actortypes == NULL) {
        return WORLD_ERR_ARG;
    }
    memset(&local, 0, sizeof local);
    local.lastFaultSlot = -1;
    if (count < 0) {
        count = 0;
    }

    for (i = 0; i < count; i++) {
        int         slot      = slots[i];
        const char *actortype = actortypes[i];
        int         rc;
        Entity     *e;

        local.attempted++;
        if (slot < 0 || slot >= WORLD_MAX_SCRIPTS || actortype == NULL) {
            local.notFound++;
            continue;
        }
        if (!Entity_IsLive(world->pool, slot)) {
            local.skippedNotLive++;
            continue;
        }
        /* Resolve exactly as PC_CallScriptFunction does (case-insensitive Services
         * lookup, entry at codeAddr + 1). A miss is a notFound, not a fault. */
        rc = World_BindActorType(world, slot, actortype);
        if (rc != WORLD_OK) {
            local.notFound++;
            continue;
        }
        local.servicesFound++;
        rc = world_run_bound(world, slot);
        local.ran++;
        if (rc != 0) {
            local.faults++;
            local.lastFault     = rc;
            local.lastFaultSlot = slot;
            if (world_fault_is_step_limit(rc)) {
                local.stepLimitFaults++;
            }
        }
        /* The spawn service is the writer of entity+0x60 (member 24). A deposit
         * made before a later fault still stands, so read member 24 after the run
         * regardless of whether it faulted. */
        e = Entity_At(world->pool, slot);
        if (e != NULL && Entity_GetInt(e, WORLD_MEMBER_SCRIPT_ROUTINE) > 0) {
            local.member24Set++;
        }
        if (!Entity_IsLive(world->pool, slot)) {
            local.destroyedDuringRun++;
        }
    }

    if (outStats != NULL) {
        *outStats = local;
    }
    return WORLD_OK;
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
