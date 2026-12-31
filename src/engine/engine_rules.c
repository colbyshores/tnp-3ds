/*
 * engine_rules.c - see engine_rules.h.
 *
 * The terminal in COMPANY's library (issue 2). Its script, co_Monitor4 of SCRIPTS.RPC, counts how often it is used: it says
 * "Unauthorized Access" twice, the third time that the guards have been notified, which they have not, and the fourth time
 * the guards shoot, and those at the helipad do not let Slade leave. Nothing tells the player that it is his doing. With the
 * remastered rules it says so each time, and does not count while that can still be read. The script stays as it is and
 * keeps its count, also in saved games.
 *
 * Provenance: original; what the script does was read from the compiled SCRIPTS.RPC with tools/pcode/rpc_dis.c.
 */
#include "engine_rules.h"

#include <stdio.h>
#include <string.h>

#include "console/console.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "pal.h"
#include "pcode/opcodes.h"
#include "pcode/prims_player.h"
#include "world/world.h"

#define TERMINAL    "co_Monitor4"
#define M_OTHER     0x0bu                 /* who used it: the script has put him there */
#define M_ROUTINE   0x17u                 /* ScriptThink calls this one when the actor is triggered */
#define MSG_TRIGGER 6
#define MSG_TOUCH   43
#define READ_TIME   5.0f                  /* seconds */

static struct {
    int      on;
    uint32_t routine;                     /* the terminal's code */
    int      count;                       /* the global variable it counts in */
    float    until;                       /* the warning is being read */
} R;

/* The variable that a routine adds 1 to at its start (I_EXGI n, I_PSHIB 1, I_ADD, I_DPGI n), or -1. */
static int counter_of(const PcodeObject *o, uint32_t routine)
{
    const size_t start = (size_t)routine - OBJECT_HEADER_SIZE + 1u;
    size_t       pc = start;
    PcodeInstr   in;

    while (pc < o->codeSize && pc < start + 48u && Pcode_DecodeOne(o->code, o->codeSize, pc, &in) == PCODE_DECODE_OK) {
        const uint8_t *c = o->code + pc;

        if (in.name != NULL && strcmp(in.name, "I_EXGI") == 0 && pc + 7u <= o->codeSize &&
            strcmp(Pcode_OpcodeName(c[2]), "I_PSHIB") == 0 && c[3] == 1u && strcmp(Pcode_OpcodeName(c[4]), "I_ADD") == 0 &&
            strcmp(Pcode_OpcodeName(c[5]), "I_DPGI") == 0 && c[6] == c[1])
            return c[1];
        pc = in.nextPc;
    }
    return -1;
}

static int before(World *w, int slot, int type)
{
    const Entity *e = Entity_ConstAt(w->pool, slot);

    if ((type != MSG_TRIGGER && type != MSG_TOUCH) || e == NULL || (uint32_t)Entity_GetInt(e, M_ROUTINE) != R.routine)
        return 0;
    return w->time < R.until ? -1 : 1;
}

/* The HUD has five lines of 23 letters, and the script has just used one, or three. */
static void after(World *w, int slot)
{
    const Entity      *e = Entity_ConstAt(w->pool, slot);
    const WorldPlayer *p = EnginePlayers_Table()->p;
    const int          used = w->vm.globals[R.count].v.i, who = e != NULL ? Entity_GetInt(e, M_OTHER) : -1;
    char               line[64];
    int                i;

    snprintf(line, sizeof line, "RULES: the library's terminal, use %d", used);
    PAL_Log(line);
    if (used < 1 || used > 3)
        return;                           /* he has been told, and wanted it */
    for (i = 0; i < ENGINE_PLAYERS_MAX && !(p[i].allocated && p[i].entity == who); i++) { }
    if (i == ENGINE_PLAYERS_MAX)
        return;
    if (used < 3) {
        EnginePlayers_TellOne(i, READ_TIME, 254, PRIMS_TEXT_GAME, "Restricted Terminal");
        EnginePlayers_TellOne(i, READ_TIME, 254, PRIMS_TEXT_GAME, "Leave it alone or the");
        EnginePlayers_TellOne(i, READ_TIME, 254, PRIMS_TEXT_GAME, "Guards will attack you");
    } else {
        EnginePlayers_TellOne(i, READ_TIME, 140, PRIMS_TEXT_GAME, "Last Warning: once more");
        EnginePlayers_TellOne(i, READ_TIME, 140, PRIMS_TEXT_GAME, "and they attack you");
    }
    R.until = w->time + READ_TIME;
}

int EngineRules_Remastered(void) { return R.on; }

void EngineRules_LevelStarts(World *w)
{
    const ObjectEntry *s;

    memset(&R, 0, sizeof R);
    World_SetMessageHook(NULL, NULL);
    R.on = Console_GetFloat("remastered_rules", 0.0f) != 0.0f;
    if (!R.on)
        return;
    PAL_Log("RULES: remastered");
    s = w->object != NULL ? Object_FindRoutine(w->object, TERMINAL) : NULL;
    R.count = -1;
    if (s != NULL && s->codeAddr != OBJECT_CODEADDR_NONE && s->codeAddr >= OBJECT_HEADER_SIZE) {
        R.routine = s->codeAddr;
        R.count = counter_of(w->object, R.routine);
    }
    if (R.count >= 0 && R.count < PC_GLOBALS_MAX)
        World_SetMessageHook(before, after);
    else
        PAL_Log("RULES: the library's terminal is not as it was in 1998, left alone");
}
