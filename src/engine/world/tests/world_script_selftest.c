/* world_script_selftest.c — spawn-prim host providers (no assets). */
#include "world/world_script.h"
#include "entity/entity.h"
#include "world/world.h"
#include "map.h"
#include "pcode/prims.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Link stubs: the provider seam and the clock/actortype dependencies. */
static PcodePrimSpawnFn g_installed_spawn;
static PcodePrimClockFn g_installed_clock;
static PcodePrimServiceFn g_installed_service;
void PcodePrims_SetSpawnProvider(PcodePrimSpawnFn fn, void *user)
{ (void)user; g_installed_spawn = fn; }
void PcodePrims_SetLevelClockProvider(PcodePrimClockFn fn, void *user)
{ (void)user; g_installed_clock = fn; }
void PcodePrims_SetServiceProvider(PcodePrimServiceFn fn, void *user)
{ (void)user; g_installed_service = fn; }
int World_BindActorType(World *w, int slot, const char *t)
{ (void)w; (void)slot; (void)t; return -1; }
const MapKeyValuePair *Map_FindKey(const Map *m, uint32_t a, const char *k)
{ (void)m; (void)a; (void)k; return NULL; }

/* VM/object stubs: the service provider is installed/tested here, and the
 * nested dispatch itself is exercised by the engine's player_spawn run. */
const ObjectEntry *Object_FindService(const PcodeObject *o, const char *n)
{ (void)o; (void)n; return NULL; }
void PcodeVm_Init(PcodeVm *vm) { (void)vm; }
void PcodeVm_BindObject(PcodeVm *vm, const PcodeObject *o) { (void)vm; (void)o; }
void PcodeVm_SetSelf(PcodeVm *vm, void *pool, int index)
{ (void)vm; (void)pool; (void)index; }
int PcodeVm_Execute(PcodeVm *vm, const uint8_t *code, size_t len, size_t pc)
{ (void)vm; (void)code; (void)len; (void)pc; return 0; }
double Engine_TotalTime(void) { return 12.5; }

int main(void)
{
    EntityPool pool;
    int spawner, created;

    EntityPool_Init(&pool);
    spawner = Entity_Spawn(&pool, 10.0f, 20.0f, 30.0f, 1.0f, 0.0f, 0.0f);
    check(spawner >= 0, "spawn a spawner");
    Entity_SetKVIndex(Entity_At(&pool, spawner), 7);

    World_InstallScriptSpawn(NULL, NULL, &pool);
    check(g_installed_spawn != NULL && g_installed_clock != NULL &&
          g_installed_service != NULL,
          "install all three script providers");
    check(World_ScriptClock(NULL) == 12.5f, "clock provider returns total time");

    created = World_ScriptSpawn(NULL, spawner, 5.5f);
    check(created >= 0 && created != spawner, "spawn creates a new entity");
    {
        Entity *e = Entity_At(&pool, created);
        Entity *s = Entity_At(&pool, spawner);
        float   o[3], a[3], so[3], sa[3];
        Entity_GetOrigin(e, o); Entity_GetOrigin(s, so);
        Entity_GetAngles(e, a); Entity_GetAngles(s, sa);
        check(o[0] == so[0] && o[1] == so[1] && o[2] == so[2],
              "new entity at the spawner origin");
        check(a[0] == sa[0] && a[1] == 0.0f && a[2] == 0.0f,
              "new entity yaw only");
        check(Entity_GetInt(e, ENTITY_O_SPAWNER / 4u) == spawner,
              "spawner index stamped (+0x24)");
        check(Entity_GetFloat(e, ENTITY_O_NEXT_THINK / 4u) == 5.5f,
              "level clock stamped (+0x64)");
        check(Entity_KVIndex(e) == 7, "world-actor KV index inherited");
    }
    check(World_ScriptSpawnCount() == 1, "spawn counter");

    Entity_Destroy(&pool, spawner);
    check(World_ScriptSpawn(NULL, spawner, 0.0f) < 0, "dead spawner returns -1");
    check(World_ScriptSpawn(NULL, -1, 0.0f) < 0, "negative spawner returns -1");

    World_InstallScriptSpawn(NULL, NULL, NULL);
    check(g_installed_spawn == NULL && g_installed_clock == NULL &&
          g_installed_service == NULL,
          "clearing uninstalls the providers");

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
