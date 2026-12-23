/*
 * world_msg_selftest.c — message pump, naturals, delay/suspend/rand, services.
 * Asset-free: bytecode is assembled by hand into a synthetic PcodeObject.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "world/world.h"
#include "pcode/prims.h"

void PAL_Log(const char *m) { (void)m; }
void *PAL_Mem_Alloc(size_t n) { return malloc(n); }
void  PAL_Mem_Free(void *p) { free(p); }

static int checks, failures;
#define CHECK(c, m) do { checks++; if (!(c)) { failures++; printf("  FAIL %s (line %d)\n", m, __LINE__); } } while (0)

enum { PSHIB = 1, PUSHF = 4, ADD = 8, END = 0x7e, SUS = 0x7d, DLY = 0x7f, RAND = 0x87 };

static uint8_t      blob[1024];
static PcodeObject  obj;
static ObjectEntry  nats[7], svcs[2];
static World        w;
static EntityPool   pool;
static int          at;          /* next free code byte */
static uint8_t      op_dpsi, op_exni, op_exnf, op_dpsf, op_exsi;

/* resolve variable opcodes by mnemonic so the test does not hardcode numbers */
static uint8_t opc(const char *name)
{
    unsigned i;
    extern const char *Pcode_OpcodeName(unsigned);
    for (i = 0; i < 139; i++) {
        const char *n = Pcode_OpcodeName(i);
        size_t k;
        if (n == NULL) continue;
        k = strlen(name);
        if (strncmp(n, name, k) == 0 && (n[k] == '\0' || n[k] == ' ')) return (uint8_t)i;
    }
    printf("no opcode %s\n", name); exit(2);
}
static void b(int v) { blob[OBJECT_HEADER_SIZE + at++] = (uint8_t)v; }
static void f32(float f) { uint8_t t[4]; int i; memcpy(t, &f, 4); b(PUSHF); for (i = 0; i < 4; i++) b(t[i]); }
static uint32_t begin(void) { uint32_t a = (uint32_t)at + OBJECT_HEADER_SIZE; b(0); return a; }

static void reset(void)
{
    static const char *nn[7] = { "AMsg", "AMsgParm1", "AMsgParm2", "AMsgParm3", "AMsgParm4", "CurrentTime", "rule_skill" };
    int i;
    memset(blob, 0, sizeof blob); memset(&obj, 0, sizeof obj); at = 0;
    obj.blob = blob; obj.blobSize = sizeof blob;
    obj.code = blob + OBJECT_HEADER_SIZE; obj.codeSize = sizeof blob - OBJECT_HEADER_SIZE;
    for (i = 0; i < 7; i++) { nats[i].name = nn[i]; nats[i].aux = (i == 0 || i == 6) ? OBJECT_VTYPE_INT : OBJECT_VTYPE_FLOAT; }
    obj.nats = nats; obj.natCount = 7; obj.globalCount = 8; obj.services = svcs;
    EntityPool_Init(&pool);
    World_Init(&w, &pool, &obj);
    World_EnableMessagePump(&w, 1);
}
static int actor(uint32_t routine, float think)
{
    int s = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
    Entity_SetInt(Entity_At(&pool, s), 0x60 / 4, (int)routine);
    Entity_SetFloat(Entity_At(&pool, s), 0x64 / 4, think);
    return s;
}
static int   mi(int s, int m) { return Entity_GetInt(Entity_At(&pool, s), (unsigned)m); }
static float mf(int s, int m) { return Entity_GetFloat(Entity_At(&pool, s), (unsigned)m); }
static uint32_t counter(void *u) { return 100u + ++*(uint32_t *)u; }
static uint32_t rng(void *u) { return *(uint32_t *)u; }

/* routine: self.m2 = self.m2*? ... count runs in m2, last AMsg in m3, Parm1 in m4,
 * Parm4 in m5; then `delay d`. Members 2..5 are plain dwords here. */
static uint32_t recorder(float d)
{
    uint32_t a = begin();
    b(op_exsi); b(2); b(PSHIB); b(1); b(ADD); b(op_dpsi); b(2);
    b(op_exni); b(0); b(op_dpsi); b(3);
    b(op_exnf); b(1); b(op_dpsf); b(4);
    b(op_exnf); b(4); b(op_dpsf); b(5);
    if (d != 0.0f) { f32(d); b(DLY); } else b(END);
    return a;
}

int main(void)
{
    uint32_t r, seed = 1000; int s, s2, i;

    op_dpsi = opc("I_DPSI"); op_dpsf = opc("I_DPSF"); op_exsi = opc("I_EXSI");
    op_exni = opc("I_EXNI"); op_exnf = opc("I_EXNF");

    /* think gate + delay accumulation is drift-free (adds to next-think, not now) */
    reset(); r = recorder(0.5f); s = actor(r, 1.0f);
    World_Tick(&w, 0.9f); CHECK(mi(s, 2) == 0, "not due yet");
    World_Tick(&w, 0.3f); CHECK(mi(s, 2) == 1 && mf(s, 25) == 1.5f, "runs once; next = 1.0 + 0.5, not now + 0.5");
    CHECK(mi(s, 3) == 0, "a timed think has AMsg 0");
    World_Tick(&w, 1.0f); CHECK(mi(s, 2) == 3, "catches up both missed thinks in one tick");

    /* messages: FIFO, delivered though the think is not due, args in order */
    reset(); r = recorder(5.0f); s = actor(r, 100.0f);
    CHECK(World_PostMessage(&w, s, 17, 1.5f, 2, 3, 4.5f) == 1, "queued");
    CHECK(World_PostMessage(&w, s, 19, 7.0f, 8, 9, 10.0f) == 1, "queued second");
    World_Tick(&w, 0.1f);
    CHECK(mi(s, 2) == 2 && mi(s, 3) == 19 && mf(s, 4) == 7.0f && mf(s, 5) == 10.0f, "both delivered, last one last");
    World_Tick(&w, 0.1f); CHECK(mi(s, 2) == 2, "queue is empty afterwards");
    CHECK(w.msg.delivered == 2 && w.msg.thinks == 0, "message accounting");

    /* refusals: no routine, dead actor; pool capacity 511 and full reuse */
    reset(); r = recorder(5.0f); s = actor(0, -1.0f);
    CHECK(World_PostMessage(&w, s, 1, 0, 0, 0, 0) == 0, "refused without a routine");
    s2 = actor(r, -1.0f);
    for (i = 0; World_PostMessage(&w, s2, 1, 0, 0, 0, 0); i++) ;
    CHECK(i == 511, "511 usable records");
    World_ClearMessages(&w, s2);
    CHECK(World_PostMessage(&w, s2, 1, 0, 0, 0, 0) == 1, "cleared records are reusable");
    Entity_Destroy(&pool, s2);
    CHECK(World_PostMessage(&w, s2, 1, 0, 0, 0, 0) == 0, "refused for a dead actor");

    /* a think with no delay trips the guard, is isolated, and does not hang */
    reset(); r = recorder(0.0f); s = actor(r, 0.0f); World_Tick(&w, 0.1f);
    CHECK(w.msg.noDelay == 1 && mf(s, 25) == -1.0f, "no-delay guard");

    /* auto-think flag: 0x2e every tick with Parm1 = clock */
    reset(); r = recorder(9.0f); s = actor(r, 1000.0f);
    Entity_SetRaw(Entity_At(&pool, s), 0x120 / 4, 2u); World_Tick(&w, 0.25f);
    CHECK(mi(s, 3) == 0x2e && mf(s, 4) == 0.25f, "auto-think message");

    /* suspend: resumes after the I_SUS with its stack intact, not from the top */
    reset(); r = begin();
    b(PSHIB); b(40); b(SUS); b(PSHIB); b(2); b(ADD); b(op_dpsi); b(2); f32(1.0f); b(DLY);
    s = actor(r, -1.0f); World_PostMessage(&w, s, 5, 0, 0, 0, 0); World_Tick(&w, 0.1f);
    CHECK(mi(s, 2) == 0 && w.msg.suspends == 1, "suspended before the store");
    World_PostMessage(&w, s, 6, 0, 0, 0, 0); World_Tick(&w, 0.1f);
    CHECK(mi(s, 2) == 42 && w.msg.resumes == 1, "resumed with 40 still on the stack");

    /* rand % n, zero operand, and a zero delay = never think again */
    reset(); r = begin();
    b(PSHIB); b(7); b(RAND); b(op_dpsi); b(2); b(PSHIB); b(0); b(RAND); b(op_dpsi); b(3); b(PSHIB); b(0); b(DLY);
    PcodePrims_SetRandProvider(rng, &seed); s = actor(r, 0.0f); World_Tick(&w, 0.1f);
    CHECK(mi(s, 2) == 1000 % 7 && mi(s, 3) == 0 && mf(s, 25) == -1.0f, "rand and zero delay");
    PcodePrims_SetRandProvider(NULL, NULL);

    /* naturals by name, typed, case-insensitive; services */
    reset(); r = recorder(0.0f); svcs[0].name = "ping"; svcs[0].codeAddr = r; obj.serviceCount = 1;
    s = actor(0, -1.0f);
    CHECK(World_SetNatural(&w, "RULE_SKILL", 2.6f) && w.vm.nats[6].value.tag == PCV_INT && w.vm.nats[6].value.v.i == 3, "int natural rounds");
    CHECK(!World_SetNatural(&w, "nope", 1.0f), "unknown natural");
    World_SetNatural(&w, "AMsgParm1", 6.0f);
    CHECK(World_RunService(&w, s, "PING") == 0 && mf(s, 4) == 6.0f, "service runs on the actor");
    CHECK(World_RunService(&w, s, "gone") == WORLD_ERR_NOTFOUND, "missing service");

    /* --- added after the audit's surviving mutants ------------------------- */
    /* all four params land in their own natural */
    reset(); r = begin();
    for (i = 1; i <= 4; i++) { b(op_exnf); b(i); b(op_dpsf); b(1 + i); }
    f32(9.0f); b(DLY); s = actor(r, 100.0f);
    World_PostMessage(&w, s, 3, 11, 12, 13, 14); World_Tick(&w, 0.1f);
    CHECK(mf(s, 2) == 11 && mf(s, 3) == 12 && mf(s, 4) == 13 && mf(s, 5) == 14, "AMsgParm1..4 in order");

    /* a routine cleared to < 0x14 mid-drain flushes the rest of the queue */
    reset(); r = begin();
    b(op_exsi); b(2); b(PSHIB); b(1); b(ADD); b(op_dpsi); b(2); b(PSHIB); b(5); b(op_dpsi); b(24); b(END);
    s = actor(r, 100.0f);
    for (i = 0; i < 3; i++) World_PostMessage(&w, s, 3, 0, 0, 0, 0);
    World_Tick(&w, 0.1f);
    CHECK(mi(s, 2) == 1 && Entity_GetInt(Entity_At(&pool, s), 0x1ac / 4) == 0, "flushed, not run");
    for (i = 1; i < WORLD_MSG_MAX && w.msg.pool[i].next == 0; i++) ;
    CHECK(i == WORLD_MSG_MAX, "flushed records are free again");

    /* the 0x8000 static record is message 0x20 */
    reset(); r = recorder(9.0f); s = actor(r, 100.0f);
    Entity_SetRaw(Entity_At(&pool, s), 0x120 / 4, 0x8000u); World_Tick(&w, 0.1f);
    CHECK(mi(s, 3) == 0x20 && mi(s, 2) == 1, "static record");

    /* draining returns every record; dropping the queue keeps a suspended process */
    reset(); r = begin(); b(SUS); b(END); s = actor(r, -1.0f);
    World_PostMessage(&w, s, 1, 0, 0, 0, 0); World_Tick(&w, 0.1f);
    for (i = 0; i < 5; i++) World_PostMessage(&w, s, 1, 0, 0, 0, 0);
    World_DropQueue(&w, s);
    CHECK(Entity_GetInt(Entity_At(&pool, s), 0x1b0 / 4) != 0, "clearMessages keeps the process");
    for (i = 0; i < 5; i++) World_PostMessage(&w, s, 1, 0, 0, 0, 0);
    World_ClearMessages(&w, s);
    CHECK(Entity_GetInt(Entity_At(&pool, s), 0x1b0 / 4) == 0, "death drops it");
    for (i = 1; i < WORLD_MSG_MAX && w.msg.pool[i].next == 0; i++) ;
    CHECK(i == WORLD_MSG_MAX, "no leaked records");

    /* delays: a negative float is stored as is; an int adds to a negative next via the clock */
    reset(); r = begin(); f32(-3.0f); b(DLY); s = actor(r, 0.0f); World_Tick(&w, 0.1f);
    CHECK(mf(s, 25) == -3.0f, "negative float delay");
    reset(); r = begin(); b(PSHIB); b(2); b(DLY); s = actor(r, -1.0f);
    World_PostMessage(&w, s, 1, 0, 0, 0, 0); World_Tick(&w, 0.5f);
    CHECK(mf(s, 25) == 2.5f, "int delay from the clock");

    /* rand: a float operand rounds (2.6 -> 3); a zero operand draws nothing */
    reset(); r = begin(); f32(2.6f); b(RAND); b(op_dpsi); b(2); b(PSHIB); b(0); b(RAND); b(op_dpsi); b(3); f32(1.0f); b(DLY);
    seed = 0; PcodePrims_SetRandProvider(counter, &seed); s = actor(r, 0.0f); World_Tick(&w, 0.1f);
    CHECK(seed == 1 && mi(s, 2) == 101 % 3, "one draw, modulo 3");
    PcodePrims_SetRandProvider(NULL, NULL);

    /* time naturals are this tick's clock; PlayerThink runs before the sweep */
    reset(); r = begin(); b(op_exnf); b(5); b(op_dpsf); b(2); b(END);
    svcs[0].name = "PlayerThink"; svcs[0].codeAddr = r; obj.serviceCount = 1;
    s = actor(0, -1.0f); s = actor(0, -1.0f); w.playerSlot = s; World_Tick(&w, 0.75f);
    CHECK(mf(s, 2) == 0.75f, "PlayerThink sees the advanced CurrentTime");
    reset(); r = begin(); b(op_exnf); b(5); b(op_dpsf); b(2); b(END);
    svcs[0].name = "PlayerThink"; svcs[0].codeAddr = r; obj.serviceCount = 1;
    s = actor(0, -1.0f); World_Tick(&w, 0.75f);
    CHECK(s == 0 && w.playerSlot == -1 && mf(s, 2) == 0.0f, "nobody plays until somebody is named");
    w.playerSlot = s; World_Tick(&w, 0.75f);
    CHECK(mf(s, 2) == 1.5f, "a player in slot 0 thinks too");

    printf("world_msg_selftest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
