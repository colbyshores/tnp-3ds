/*
 * world_msg.c — see world_msg.h. Spec-derived; retail addresses per function.
 *
 * Provenance: spec-derived (GPL v2 posture), see world_msg.h.
 */
#include "../engine_prof.h"
#include "world_msg.h"

#include <math.h>
#include <string.h>

#include "world.h"

#define E_O_NEXT_THINK 0x64u
#define E_O_PROCFLAGS  0x120u     /* bit0 has PCsav, bit1 auto-think, 0x8000 static */
#define E_O_MSG_HEAD   0x1acu     /* int16 pool index, 0 = empty */
#define E_O_MSG_TAIL   0x1aeu
#define E_O_PCSAV      0x1b0u     /* retail: pointer. Port: co[] index + 1, 0 = none */
#define E_O_ROUTINE    0x60u
#define ROUTINE_MIN    0x14       /* PINNED: +0x60 below the object header = "no
                                     routine": the rest of the queue is flushed */

static int16_t get16(const Entity *e, unsigned off)
{ int16_t v; memcpy(&v, (const uint8_t *)e + off, sizeof v); return v; }
static void set16(Entity *e, unsigned off, int16_t v)
{ memcpy((uint8_t *)e + off, &v, sizeof v); }

/* ---- naturals ----------------------------------------------------------- */

static int ci_eq(const char *a, const char *b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        int x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

/* The place where the last search for a name at that address ended is looked at first. */
static int nat_index(const World *w, const char *name)
{
    static const void *object;
    static uint8_t     last[64];
    uint8_t           *at = &last[((uintptr_t)name >> 2) % 64u];
    uint32_t           i;

    if (w->object == NULL || name == NULL)
        return -1;
    if (object != (const void *)w->object) {
        object = w->object;
        memset(last, 0, sizeof last);
    }
    i = *at;
    if (i < w->object->natCount && i < PC_NATS_MAX && w->object->nats[i].name != NULL &&
        ci_eq(w->object->nats[i].name, name))
        return (int)i;
    for (i = 0; i < w->object->natCount && i < PC_NATS_MAX; i++)
        if (w->object->nats[i].name != NULL && ci_eq(w->object->nats[i].name, name)) {
            *at = (uint8_t)(i < 256u ? i : 0u);
            return (int)i;
        }
    return -1;
}

static void nat_store(World *w, int idx, float value)
{
    PcodeValue *v;

    if (idx < 0)
        return;
    v = &w->vm.nats[idx].value;
    switch (w->object->nats[idx].aux) {
    case OBJECT_VTYPE_INT:
        v->tag = (uint8_t)PCV_INT;
        v->v.i = (value >= -2147483648.0f && value < 2147483648.0f)
                 ? (int32_t)lrintf(value) : 0;
        break;
    case OBJECT_VTYPE_FLOAT:
        v->tag = (uint8_t)PCV_FLOAT;
        v->v.f = value;
        break;
    default:            /* string naturals are not numeric: leave untouched */
        break;
    }
}

int World_NaturalAt(const World *w, const char *name) { return w != NULL ? nat_index(w, name) : -1; }

int World_StoreNatural(World *w, int at, float value)
{
    if (w == NULL || w->object == NULL || at < 0 || at >= (int)w->object->natCount || at >= PC_NATS_MAX)
        return 0;
    nat_store(w, at, value);
    return 1;
}

int World_LoadNatural(const World *w, int at, float *out)
{
    const PcodeValue *v;

    if (w == NULL || w->object == NULL || out == NULL || at < 0 || at >= (int)w->object->natCount || at >= PC_NATS_MAX)
        return 0;
    v = &w->vm.nats[at].value;
    *out = (v->tag == (uint8_t)PCV_FLOAT) ? v->v.f : (float)v->v.i;
    return 1;
}

int World_SetNatural(World *w, const char *name, float value)
{
    return World_StoreNatural(w, World_NaturalAt(w, name), value);
}

int World_GetNatural(const World *w, const char *name, float *out)
{
    return World_LoadNatural(w, World_NaturalAt(w, name), out);
}

void World_EnableMessagePump(World *w, int enable)
{
    static const char *const parm[4] = {
        "AMsgParm1", "AMsgParm2", "AMsgParm3", "AMsgParm4"
    };
    int i;

    if (w == NULL)
        return;
    w->msg.enabled  = enable ? 1 : 0;
    w->msg.natAMsg  = nat_index(w, "AMsg");
    w->msg.natTime  = nat_index(w, "CurrentTime");
    w->msg.natFrame = nat_index(w, "FrameTime");
    for (i = 0; i < 4; i++)
        w->msg.natParm[i] = nat_index(w, parm[i]);
}

/* ---- queue -------------------------------------------------------------- */

int World_PostMessage(World *w, int slot, int type,
                      float p1, float p2, float p3, float p4)
{
    Entity   *e;
    WorldMsg *m;
    int       i;
    int16_t   tail;

    if (w == NULL || w->pool == NULL || !Entity_IsLive(w->pool, slot))
        return 0;
    e = Entity_At(w->pool, slot);
    if (e == NULL || Entity_GetInt(e, E_O_ROUTINE / 4u) == 0)
        return 0;
    for (i = 1; i < WORLD_MSG_MAX && w->msg.pool[i].next != 0; i++)
        ;
    if (i >= WORLD_MSG_MAX) {
        w->msg.dropped++;
        return 0;
    }
    m = &w->msg.pool[i];
    m->type = type;
    m->p[0] = p1; m->p[1] = p2; m->p[2] = p3; m->p[3] = p4;
    m->next = -1;                   /* non-zero `next` is what marks a slot used */
    tail = get16(e, E_O_MSG_TAIL);
    if (tail > 0 && tail < WORLD_MSG_MAX)
        w->msg.pool[tail].next = i;
    else
        set16(e, E_O_MSG_HEAD, (int16_t)i);
    set16(e, E_O_MSG_TAIL, (int16_t)i);
    w->msg.posted++;
    return 1;
}

/* Pop the head into *out; type 0 when the queue is empty (FUN_00459b30). */
static void msg_pop(World *w, Entity *e, WorldMsg *out)
{
    int16_t h = get16(e, E_O_MSG_HEAD);

    memset(out, 0, sizeof *out);
    if (h <= 0 || h >= WORLD_MSG_MAX)
        return;
    *out = w->msg.pool[h];
    if (out->next <= 0) {
        set16(e, E_O_MSG_HEAD, 0);
        set16(e, E_O_MSG_TAIL, 0);
    } else {
        set16(e, E_O_MSG_HEAD, (int16_t)out->next);
    }
    w->msg.pool[h].next = 0;
}

/* clearMessages 0x44ec30: empty the queue only; a suspended process survives. */
void World_DropQueue(World *w, int slot)
{
    Entity  *e;
    WorldMsg m;

    if (w == NULL || w->pool == NULL || (e = Entity_At(w->pool, slot)) == NULL)
        return;
    while (get16(e, E_O_MSG_HEAD) > 0 && get16(e, E_O_MSG_HEAD) < WORLD_MSG_MAX)
        msg_pop(w, e, &m);
}

/* Actor_Destroy 0x402660: drain the queue AND drop the saved process. Must run for
 * every dying actor: records are only returned to the 511-entry pool by a pop. */
void World_ClearMessages(World *w, int slot)
{
    Entity  *e;
    int32_t  c;

    if (w == NULL || w->pool == NULL || (e = Entity_At(w->pool, slot)) == NULL)
        return;
    World_DropQueue(w, slot);
    c = Entity_GetInt(e, E_O_PCSAV / 4u);
    if (c > 0 && c <= WORLD_COROUTINE_MAX && w->msg.co[c - 1].owner == slot + 1)
        w->msg.co[c - 1].owner = 0;
    Entity_SetInt(e, E_O_PCSAV / 4u, 0);
}

void World_ResetMessages(World *w)
{
    if (w == NULL)
        return;
    memset(w->msg.pool, 0, sizeof w->msg.pool);
    memset(w->msg.co, 0, sizeof w->msg.co);
}

void World_BeginFrame(World *w, float dt)
{
    nat_store(w, w->msg.natTime, w->time);
    nat_store(w, w->msg.natFrame, dt);
    /* SV_RunServerThink 0x44d930 runs ahead of the actor sweep, on the same clock. */
    if (w->playersThink != NULL)
        w->playersThink(w);
    else if (w->playerSlot >= 0 && Entity_IsLive(w->pool, w->playerSlot))
        (void)World_RunService(w, w->playerSlot, "PlayerThink");
}

/* ---- running ------------------------------------------------------------ */

static void vm_enter(World *w, int slot)
{
    PcodeVm *vm = &w->vm;

    vm->sp = 0;
    vm->fault = 0;
    vm->frameDepth = 1;
    vm->localsBase = 0;
    vm->localCount = 0;
    memset(vm->locals, 0, sizeof vm->locals);
    PcodeVm_SetSelf(vm, Entity_VMSelf(w->pool, 0), slot);
    vm->clock = w->time;
}

static WorldCoroutine *co_get(World *w, const Entity *e, int slot)
{
    int32_t c = Entity_GetInt(e, E_O_PCSAV / 4u);
    if (c <= 0 || c > WORLD_COROUTINE_MAX || w->msg.co[c - 1].owner != slot + 1)
        return NULL;
    return &w->msg.co[c - 1];
}

/* I_SUS: copy the live process out of the VM. 0 when the store is full. */
static int co_save(World *w, Entity *e, int slot)
{
    WorldCoroutine *c = co_get(w, e, slot);
    int             i;

    for (i = 0; c == NULL && i < WORLD_COROUTINE_MAX; i++) {
        int o = w->msg.co[i].owner;
        /* free, or its owner died / was reused without going through a clear */
        if (o == 0 || !Entity_IsLive(w->pool, o - 1) ||
            Entity_GetInt(Entity_At(w->pool, o - 1), E_O_PCSAV / 4u) != i + 1) {
            c = &w->msg.co[i];
            Entity_SetInt(e, E_O_PCSAV / 4u, i + 1);
        }
    }
    if (c == NULL)
        return 0;
    c->owner = slot + 1;
    c->pc    = w->vm.resumePc;
    c->sp    = w->vm.sp;
    memcpy(c->stack, w->vm.stack, sizeof c->stack);
    memcpy(c->locals, w->vm.locals, sizeof c->locals);
    memcpy(c->frames, w->vm.frames, sizeof c->frames);
    c->localCount = w->vm.localCount;
    c->localsBase = w->vm.localsBase;
    c->frameDepth = w->vm.frameDepth;
    Entity_SetRaw(e, E_O_PROCFLAGS / 4u, Entity_GetRaw(e, E_O_PROCFLAGS / 4u) | 1u);
    w->msg.suspends++;
    return 1;
}

/* One interpreter entry for a message or think. */
static void run_process(World *w, Entity *e, int slot)
{
    const uint8_t  *code;
    size_t          len, pc;
    int             rc;
    WorldCoroutine *c = co_get(w, e, slot);

    if (c == NULL &&
        !World_ResolveCode(w, (uint32_t)Entity_GetInt(e, E_O_ROUTINE / 4u),
                           &code, &len, &pc)) {
        World_RecordFault(w, slot, WORLD_FAULT_ENTRY_RANGE);
        return;
    }
    if (w->object == NULL) {            /* a process left without its code */
        World_RecordFault(w, slot, WORLD_FAULT_ENTRY_RANGE);
        return;
    }
    vm_enter(w, slot);
    if (c != NULL) {
        w->vm.sp = c->sp;
        memcpy(w->vm.stack, c->stack, sizeof c->stack);
        memcpy(w->vm.locals, c->locals, sizeof c->locals);
        memcpy(w->vm.frames, c->frames, sizeof c->frames);
        w->vm.localCount = c->localCount;
        w->vm.localsBase = c->localsBase;
        w->vm.frameDepth = c->frameDepth;
        w->msg.resumes++;
        rc = PcodeVm_Resume(&w->vm, w->object->code, w->object->codeSize, c->pc);
    } else {
        rc = PcodeVm_Execute(&w->vm, code, len, pc);
    }
    w->stats.runs++;
    if (rc != 0)
        World_RecordFault(w, slot, rc);
    else if (w->vm.suspended && Entity_IsLive(w->pool, slot) && !co_save(w, e, slot))
        World_RecordFault(w, slot, WORLD_FAULT_ENTRY_RANGE);
    if (c != NULL && (Entity_GetRaw(e, E_O_PROCFLAGS / 4u) & 1u) == 0u) {
        c->owner = 0;               /* the script cleared bit 0: process is done */
        Entity_SetInt(e, E_O_PCSAV / 4u, 0);
    }
}

static int  (*g_before)(World *w, int slot, int type);
static void (*g_after)(World *w, int slot);

void World_SetMessageHook(int (*before)(World *w, int slot, int type), void (*after)(World *w, int slot))
{
    g_before = before;
    g_after = after;
}

static int pump_entity(World *w, int slot)
{
    Entity  *e;
    WorldMsg m;
    int      guard = WORLD_PUMP_GUARD;
    int      i;

    if (w == NULL || w->pool == NULL || !Entity_IsLive(w->pool, slot))
        return 0;
    e = Entity_At(w->pool, slot);
    if (e == NULL || Entity_GetInt(e, E_O_ROUTINE / 4u) <= 0)
        return 1;                   /* no routine: animation still advances */

    if (Entity_GetRaw(e, E_O_PROCFLAGS / 4u) & 2u)
        (void)World_PostMessage(w, slot, WORLD_AMSG_AUTO_THINK, w->time,
                                -1.0f, -1.0f, -1.0f);

    w->msg.running++;
    if (Entity_GetRaw(e, E_O_PROCFLAGS / 4u) & 0x8000u) {
        /* PINNED: the static record at 0x515500 (type 0x20) replaces the FIRST pop
         * only; later iterations read the actor's own queue. */
        memset(&m, 0, sizeof m);
        m.type = 0x20;
    } else {
        msg_pop(w, e, &m);
    }
    for (;;) {
        float next = Entity_GetFloat(e, E_O_NEXT_THINK / 4u);

        if (m.type == 0 && (next < 0.0f || w->time < next))
            break;                              /* nothing queued, not due */
        if (--guard == 0) {
            /* PORT DECISION: retail prints "No delay for Actor", leaves +0x64 alone
             * and so re-runs the actor 10000 times EVERY frame. The port counts it,
             * then parks the actor until a message arrives. */
            w->msg.noDelay++;
            World_RecordFault(w, slot, WORLD_FAULT_NO_DELAY);
            Entity_SetFloat(e, E_O_NEXT_THINK / 4u, -1.0f);
            break;
        }
        nat_store(w, w->msg.natAMsg, (float)m.type);
        for (i = 0; i < 4; i++)
            nat_store(w, w->msg.natParm[i], m.p[i]);
        if (m.type != 0) w->msg.delivered++; else w->msg.thinks++;

        {
            uint32_t  faults = w->stats.faults;
            const int hook = g_before != NULL ? g_before(w, slot, m.type) : 0;

            if (hook >= 0)
                run_process(w, e, slot);
            if (hook > 0 && g_after != NULL)
                g_after(w, slot);
            if (!Entity_IsLive(w->pool, slot)) {
                w->stats.destroyedDuringRun++;
                w->msg.running--;
                return 0;
            }
            /* PORT GUARD: a faulted think never reached its `delay`, so it would be
             * re-entered until the guard trips. Retry next frame instead. */
            if (w->stats.faults != faults && m.type == 0)
                break;
        }
        msg_pop(w, e, &m);
        if ((uint32_t)Entity_GetInt(e, E_O_ROUTINE / 4u) < ROUTINE_MIN) {
            while (m.type != 0)
                msg_pop(w, e, &m);
            break;
        }
    }
    w->msg.running--;
    return 1;
}

/* Nothing queued, nothing due: pump_entity would only say so. That is most actors in most
 * frames, and not worth reading the profile's clock for twice. */
static int nothing_to_do(const World *w, int slot)
{
    const Entity *e = w != NULL ? Entity_ConstAt(w->pool, slot) : NULL;
    float         next;

    if (e == NULL || !Entity_IsPresent(e) || Entity_GetInt(e, E_O_ROUTINE / 4u) <= 0 ||
        (Entity_GetRaw(e, E_O_PROCFLAGS / 4u) & 0x8002u) != 0u)
        return 0;
    next = Entity_GetFloat(e, E_O_NEXT_THINK / 4u);
    return get16(e, E_O_MSG_HEAD) == 0 && (next < 0.0f || w->time < next);
}

int World_PumpEntity(World *w, int slot)
{
    int was, live;

    if (nothing_to_do(w, slot))
        return 1;
    was = Prof_Enter(PROF_SCRIPTS);
    live = pump_entity(w, slot);

    Prof_Leave(was);
    return live;
}

static int run_code(World *w, int slot, uint32_t codeAddr)
{
    const uint8_t *code;
    size_t         len, pc;
    int            rc;

    if (!World_ResolveCode(w, codeAddr, &code, &len, &pc))
        return WORLD_ERR_NOTFOUND;
    if (w->msg.running) {
        /* The shared VM is mid-run (an engine hook fired from inside a script):
         * use a private VM and share only globals/naturals, like the runService
         * prim. Retail saves and restores its two stacks here for the same reason. */
        PcodeVm nested = w->vm;
        nested.sp = 0;
        nested.frameDepth = 1;
        nested.localsBase = 0;
        PcodeVm_SetSelf(&nested, Entity_VMSelf(w->pool, 0), slot);
        nested.clock = w->time;
        rc = PcodeVm_Execute(&nested, code, len, pc);
        memcpy(w->vm.globals, nested.globals, sizeof w->vm.globals);
        memcpy(w->vm.nats, nested.nats, sizeof w->vm.nats);
        w->stats.runs++;
        if (rc != 0)
            World_RecordFault(w, slot, rc);
        return rc;
    }
    w->msg.running++;
    vm_enter(w, slot);
    rc = PcodeVm_Execute(&w->vm, code, len, pc);
    w->msg.running--;
    w->stats.runs++;
    if (rc != 0)
        World_RecordFault(w, slot, rc);
    return rc;
}

static int run_service(World *w, int slot, const char *service)
{
    const ObjectEntry *svc;

    if (w == NULL || w->pool == NULL || service == NULL)
        return WORLD_ERR_ARG;
    if (w->object == NULL)
        return WORLD_ERR_NOOBJ;
    svc = Object_FindService(w->object, service);
    return svc != NULL ? run_code(w, slot, svc->codeAddr) : WORLD_ERR_NOTFOUND;
}

int World_RunRoutine(World *w, int slot, uint32_t codeAddr)
{
    int was, rc;

    if (w == NULL || w->pool == NULL || w->object == NULL)
        return WORLD_ERR_NOTFOUND;
    was = Prof_Enter(PROF_SCRIPTS);
    rc = run_code(w, slot, codeAddr);
    Prof_Leave(was);
    return rc;
}

int World_RunService(World *w, int slot, const char *service)
{
    int was = Prof_Enter(PROF_SCRIPTS);
    int rc = run_service(w, slot, service);

    Prof_Leave(was);
    return rc;
}
