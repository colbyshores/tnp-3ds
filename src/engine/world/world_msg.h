/*
 * world_msg.h — actor message queue, message pump, naturals, coroutines.
 *
 * Provenance: spec-derived (GPL v2 posture). Retail counterparts:
 *   World_PostMessage   FUN_00459ba0  append {type,p1..p4} to an actor's queue
 *   queue head pop      FUN_00459b30
 *   World_PumpEntity    FUN_00459510  drain the queue, then think when due
 *   World_RunService    FUN_00459280 / FUN_00459320 (service by name on an actor)
 *   naturals            console variables, bound to the object's Nats table BY NAME
 *
 * THE ARGUMENT MAPPING (was recorded as OPEN in world.c / pcode-messages.md §4).
 * The pump stores the message into DAT_006d494c/9cc/98c/a4c/a0c. Those are the
 * value fields (+0xc) of five console variables registered at decomp:71834-71838:
 *   0x6d4940 "AMsg"  0x6d49c0 "AMsgParm1"  0x6d4980 "AMsgParm2"
 *   0x6d4a40 "AMsgParm3"  0x6d4a00 "AMsgParm4"
 * and SCRIPTS.RPC declares naturals with exactly those names (Nats 0..4). So the
 * slot is found by name, never by a guessed index.
 */
#ifndef TNP_WORLD_MSG_H
#define TNP_WORLD_MSG_H

#include <stddef.h>
#include <stdint.h>

#include "pcode/vm.h"

struct World;

#define WORLD_MSG_MAX       512     /* PINNED pool size; slot 0 = empty sentinel */
#define WORLD_COROUTINE_MAX 32      /* PORT: retail MM_TagMallocs each PCsav     */
#define WORLD_PUMP_GUARD    10000   /* PINNED drain-loop guard                   */

/* Message ids the engine itself raises (producer sites in retail). */
enum {
    WORLD_AMSG_THINK      = 0x00,   /* timed think, no queued record            */
    WORLD_AMSG_AUTO_THINK = 0x2e    /* +0x120 bit 1, once per frame             */
};

typedef struct WorldMsg {
    int32_t type;                   /* 0 = free / empty                         */
    float   p[4];
    int32_t next;                   /* pool index, -1 = end                     */
} WorldMsg;

typedef struct WorldCoroutine {
    int        owner;               /* entity slot + 1, 0 = free                */
    size_t     pc;
    PcodeValue stack[PC_STACK_MAX];
    int        sp;
    PcodeValue locals[PC_LOCALS_MAX];
    int        localCount;
    int        localsBase;
    PcodeFrame frames[PC_FRAME_MAX];
    int        frameDepth;
} WorldCoroutine;

typedef struct WorldMsgState {
    int            enabled;         /* 0 = legacy "run the entry every tick"    */
    int            running;         /* a top-level run is on the shared VM       */
    int            natAMsg, natParm[4], natTime, natFrame;   /* -1 = undeclared  */
    WorldMsg       pool[WORLD_MSG_MAX];
    WorldCoroutine co[WORLD_COROUTINE_MAX];
    uint32_t       posted, dropped, delivered, thinks, noDelay, suspends, resumes;
} WorldMsgState;

/* Switch World_Tick to the retail pump. Resolves the naturals of the bound object;
 * call again after World_SetObject. */
void World_EnableMessagePump(struct World *w, int enable);

/* Append a message. Refused (0) when the actor is not live, has no routine
 * (+0x60 == 0), or the pool is full; returns 1 when queued. Unused params: -1.0f. */
int World_PostMessage(struct World *w, int slot, int type,
                      float p1, float p2, float p3, float p4);

/* Drop every queued message (the `clearMessages` prim). */
void World_DropQueue(struct World *w, int slot);

/* Drop the queue and any suspended process: call for every dying actor. */
void World_ClearMessages(struct World *w, int slot);

/* Empty the whole pool and all suspended processes (level start, 0x450dd0). */
void World_ResetMessages(struct World *w);

/* Refresh CurrentTime/FrameTime and run the player's think; World_Tick calls it
 * after advancing the clock and before the actor sweep. */
void World_BeginFrame(struct World *w, float dt);

/* PORT: for engine_rules.c. `before` sees each message (type 0 = a think) before the actor's script does: 0 = it is nothing
 * to him, 1 = `after` is to be called when the script has run, -1 = the script does not get it. NULL = nobody looks. */
void World_SetMessageHook(int (*before)(struct World *w, int slot, int type), void (*after)(struct World *w, int slot));

/* Run the actor's messages/think for this frame. Returns 1 when the rest of its
 * per-frame work (animation) should run, 0 when the actor died. */
int World_PumpEntity(struct World *w, int slot);

/* Run a named service on `slot` now, from outside any script. VM rc (0 = ok) or a
 * negative world_result; a missing service is WORLD_ERR_NOTFOUND. Services called
 * FROM a script go through World_ScriptRunService (nested VM) instead. */
int World_RunService(struct World *w, int slot, const char *service);

/* The same for a routine that needs no arguments, by its address as actors hold it (Object_FindRoutineByAddr). */
int World_RunRoutine(struct World *w, int slot, uint32_t codeAddr);

/* AMsg* are VM naturals only: the port does not mirror them as console variables.
 * Naturals by name. The value is stored with the natural's declared type (an int
 * natural is rounded). Returns 0 when the object declares no such natural. */
int World_SetNatural(struct World *w, const char *name, float value);
int World_GetNatural(const struct World *w, const char *name, float *out);
/* The same in two steps, for whoever wants one again and again: its place, -1 = there is none, which holds as
 * long as the scripts (w->object) are the same. */
int World_NaturalAt(const struct World *w, const char *name);
int World_StoreNatural(struct World *w, int at, float value);
int World_LoadNatural(const struct World *w, int at, float *out);

#endif /* TNP_WORLD_MSG_H */
