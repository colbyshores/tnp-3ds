/*
 * world_level.c — see world_level.h. Spec-derived.
 *
 * Provenance: spec-derived (GPL v2 posture), see world_level.h.
 */
#include "world_level.h"

#include <math.h>
#include <string.h>

#include "entity/entity.h"
#include "map/map.h"
#include "pal.h"
#include "pcode/prims.h"
#include "world.h"

static WorldStartSpot g_spots[WORLD_START_SPOTS];
static int            g_spot_count;

static int (*g_poly_claim)(int slot);
void World_SetPolyClaim(int (*fn)(int slot)) { g_poly_claim = fn; }

static void (*g_destroy_hook)(int slot);
void World_SetDestroyHook(void (*fn)(int slot)) { g_destroy_hook = fn; }

/* What an actor carries goes with it, weapons and then items (0x402660, line 1132). The
 * template of a spawner, for one, is created, armed and removed again. */
static void destroy_carried(World *w, EntityPool *pool, int slot, unsigned chain)
{
    Entity *e = Entity_At(pool, slot);
    int     item;

    while ((item = Entity_GetInt(e, chain / 4u)) != -1) {
        Entity *it = Entity_At(pool, item);

        if (item == slot || !Entity_IsLive(pool, item)) {       /* the first: PORT GUARD */
            Entity_SetInt(e, chain / 4u, -1);
            PAL_Log("inventory: inactive item");
            break;
        }
        Entity_SetInt(e, chain / 4u, Entity_GetInt(it, chain / 4u));
        Entity_SetInt(it, chain / 4u, -1);
        World_DestroyActor(w, pool, item);
    }
}

void World_DestroyActor(World *w, EntityPool *pool, int slot)
{
    if (!Entity_IsLive(pool, slot))
        return;
    destroy_carried(w, pool, slot, ENTITY_O_WEAPON_CHAIN);
    destroy_carried(w, pool, slot, ENTITY_O_ITEM_CHAIN);
    if (g_destroy_hook != NULL)
        g_destroy_hook(slot);
    World_ClearMessages(w, slot);
    Entity_Destroy(pool, slot);
}

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* Case-insensitive compare of a fixed 32-byte map field with a C string. */
static int field_is(const char *field, const char *s)
{
    int i;
    for (i = 0; i < (int)MAP_KV_LEN; i++) {
        if (lower((unsigned char)field[i]) != lower((unsigned char)s[i])) return 0;
        if (s[i] == '\0') return 1;
    }
    return s[i] == '\0';
}

static const MapKeyValuePair *wa_kv(const Map *map, const MapWorldActor *wa, int i)
{
    int32_t x = wa->kvIndices[i];
    return (x >= 0 && (uint32_t)x < map->kvCount) ? &map->kvpairs[x] : NULL;
}

/* 0x497ea0: does any ONE pair of the actor match both key and value? (An actor may
 * carry the same key several times, e.g. five `netgame` pairs.) */
static int wa_has(const Map *map, const MapWorldActor *wa, const char *key,
                  const char *value)
{
    int i;
    for (i = 0; i < wa->kvCount; i++) {
        const MapKeyValuePair *p = wa_kv(map, wa, i);
        if (p != NULL && field_is(p->key, key) && field_is(p->value, value))
            return 1;
    }
    return 0;
}

int World_QueryService(World *w, const char *service, float a1, float a2,
                       float a3, float a4)
{
    float r = a1;       /* also the answer of an object without these naturals */

    (void)World_SetNatural(w, "AMsgParm1", a1);
    (void)World_SetNatural(w, "AMsgParm2", a2);
    (void)World_SetNatural(w, "AMsgParm3", a3);
    (void)World_SetNatural(w, "AMsgParm4", a4);
    /* PINNED 0x47de48: the answer is AMsg (fld ds:0x6d494c). PORT DECISION: a missing
     * service echoes a1; retail returns whatever AMsg last held. All shipped ones exist. */
    if (World_RunService(w, 0, service) != WORLD_ERR_NOTFOUND)
        (void)World_GetNatural(w, "AMsg", &r);
    return (int)lrintf(r);
}

/* The mode answers the filter needs; one query per level, not per actor (the
 * services are pure functions of the game mode). */
typedef struct {
    int  noDM, noCoop, noAss, noYaht, noCTC, noBBall, noSingle, competitive;
    int  skill, haveStartKey;
    const char *from;
} LevelFilter;

static int actor_allowed(const Map *map, const MapWorldActor *wa, const LevelFilter *f)
{
    static const char *const digit[4] = { "0", "1", "2", "3" };

    if (f->noDM     && wa_has(map, wa, "netgame", "NODEATHMATCH"))  return 0;
    if (f->noCoop   && (wa_has(map, wa, "netgame", "NOCOOPERATIVE") ||
                        wa_has(map, wa, "netgame", "NOCOOP")))      return 0;
    if (f->noAss    && wa_has(map, wa, "netgame", "NOASSASSIN"))    return 0;
    if (f->noYaht   && wa_has(map, wa, "netgame", "NOYAHTZEE"))     return 0;
    if (f->noCTC    && wa_has(map, wa, "netgame", "NOCTC"))         return 0;
    if (f->noBBall  && wa_has(map, wa, "netgame", "NOBBALL"))       return 0;
    if (f->noSingle && wa_has(map, wa, "netgame", "NOSINGLE"))      return 0;
    if (f->skill >= 0 && f->skill <= 3 &&
        wa_has(map, wa, "NOSKILL", digit[f->skill]))                return 0;

    /* Only start spots are tied to the level the player arrives from. */
    if (wa_has(map, wa, "actortype", "startspot") && !f->competitive) {
        if (f->from[0] != '\0') return wa_has(map, wa, "fromlevel", f->from);
        if (f->haveStartKey)    return wa_has(map, wa, "fromlevel", "start");
    }
    return 1;
}

static int parse_int(const char *s)
{
    int v = 0, neg = 0, n = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-' || *s == '+') neg = (*s++ == '-');
    while (*s >= '0' && *s <= '9' && n++ < 9) v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

static void add_start_spot(const Map *map, const MapWorldActor *wa)
{
    WorldStartSpot *sp;
    int             i;

    if (g_spot_count >= WORLD_START_SPOTS) return;
    sp = &g_spots[g_spot_count++];
    memset(sp, 0, sizeof *sp);
    sp->x = wa->origin[0]; sp->y = wa->origin[1]; sp->z = wa->origin[2];
    for (i = 0; i < wa->kvCount; i++) {
        const MapKeyValuePair *p = wa_kv(map, wa, i);
        if (p != NULL && (field_is(p->key, "roll") || field_is(p->key, "angle")))
            sp->yaw = (float)parse_int(p->value) * 0.017453292f;   /* last one wins */
    }
}

static int run_named(World *w, int slot, const char *svc, WorldLevelStats *st)
{
    int rc = World_RunService(w, slot, svc);
    if (rc == WORLD_ERR_NOTFOUND) { st->missingService++; return 0; }
    st->services++;
    return 1;
}

static void run_level_service(World *w, const char *level, const char *suffix,
                              const char *fallback, WorldLevelStats *st)
{
    char   name[WORLD_LEVEL_NAME + 8];
    size_t n = 0, k;

    for (; level[n] != '\0' && n < WORLD_LEVEL_NAME; n++) name[n] = level[n];
    for (k = 0; suffix[k] != '\0'; k++) name[n + k] = suffix[k];
    name[n + k] = '\0';
    if (!run_named(w, 0, name, st))
        (void)run_named(w, 0, fallback, st);
}

int World_SpawnLevel(World *w, Map *map, EntityPool *pool, const char *level,
                     const char *fromLevel, WorldLevelStats *stats)
{
    return World_SpawnLevelEx(w, map, pool, level, fromLevel, 0u, stats);
}

int World_SpawnLevelEx(World *w, Map *map, EntityPool *pool, const char *level,
                       const char *fromLevel, unsigned flags, WorldLevelStats *stats)
{
    WorldLevelStats local;
    LevelFilter     f;
    float           mode = 0.0f, skill = 2.0f;
    uint32_t        i, k;

    if (w == NULL || map == NULL || pool == NULL || level == NULL)
        return WORLD_ERR_ARG;
    memset(&local, 0, sizeof local);
    g_spot_count = 0;
    World_ResetMessages(w);            /* PINNED: 0x450dd0, before common_pre */
    /* PINNED: Actor_Create advances its cursor BEFORE testing a slot, so a fresh
     * level fills from slot 1 and slot 0 (the self of the level services) is last. */
    pool->cursor = 1u;

    (void)run_named(w, 0, "common_pre", &local);
    run_level_service(w, level, "_pre", "default_pre", &local);

    (void)World_GetNatural(w, "rule_netgame", &mode);
    (void)World_GetNatural(w, "rule_skill", &skill);
    memset(&f, 0, sizeof f);
    f.from = (fromLevel != NULL) ? fromLevel : "";
    {   /* PINNED: arriving from the level itself counts as a fresh start. */
        size_t n = 0;
        while (f.from[n] != '\0' && lower((unsigned char)f.from[n]) == lower((unsigned char)level[n])) n++;
        if (f.from[n] == '\0' && level[n] == '\0') f.from = "";
    }
    f.skill       = (int)lrintf(skill);
    f.noDM        = World_QueryService(w, "netgame_NoAllowDM",   mode, 0, 0, 0);
    f.noCoop      = World_QueryService(w, "netgame_NoAllowCoop", mode, 0, 0, 0);
    f.noAss       = World_QueryService(w, "netgame_NoAllowAss",  mode, 0, 0, 0);
    f.noYaht      = World_QueryService(w, "netgame_NoAllowYaht", mode, 0, 0, 0);
    f.noCTC       = World_QueryService(w, "netgame_NoAllowCTC",  mode, 0, 0, 0);
    f.noBBall     = World_QueryService(w, "netgame_NoAllowBBall", mode, 0, 0, 0);
    f.noSingle    = World_QueryService(w, "netgame_NoAllowSin",  mode, 0, 0, 0);
    f.competitive = World_QueryService(w, "netgame_isCompetitive", mode, 0, 0, 0);
    for (k = 0; k < map->kvCount && !f.haveStartKey; k++)
        f.haveStartKey = field_is(map->kvpairs[k].key, "fromlevel") &&
                         field_is(map->kvpairs[k].value, "start");

    for (i = 0; i < map->worldActorCount; i++) {
        const MapWorldActor *wa = &map->worldActors[i];
        char    type[MAP_KV_LEN + 1] = "";
        int     slot, n, poly = (wa->polyIndex >= 0);
        Entity *e;

        for (n = 0; n < wa->kvCount; n++) {
            const MapKeyValuePair *p = wa_kv(map, wa, n);
            if (p != NULL && field_is(p->key, "actortype")) {
                memcpy(type, p->value, MAP_KV_LEN);
                break;
            }
        }
        if (!poly) {
            if (type[0] == '\0') continue;
            if (!actor_allowed(map, wa, &f)) { local.filtered++; continue; }
            if (field_is(type, "startspot")) { add_start_spot(map, wa); continue; }
        }
        if ((flags & WORLD_SPAWN_NO_ACTORS) != 0u) continue;

        slot = Entity_Spawn(pool, wa->origin[0], wa->origin[1], wa->origin[2],
                            0.0f, 0.0f, 0.0f);
        if (slot < 0 || (e = Entity_At(pool, slot)) == NULL) { local.spawnFailed++; continue; }
        Entity_SetFloat(e, ENTITY_O_NEXT_THINK / 4u, World_Time(w));
        Entity_SetKVIndex(e, (int32_t)i);
        if (poly) {
            Entity_SetInt(e, ENTITY_O_UNION_08 / 4u, wa->polyIndex);
            Entity_OrFlags(e, ENTITY_FLAG_POLYOBJ);
        }
        for (n = 0; n < wa->kvCount; n++) {
            const MapKeyValuePair *p = wa_kv(map, wa, n);
            char key[MAP_KV_LEN + 1], val[MAP_KV_LEN + 1];
            if (p == NULL) continue;
            memcpy(key, p->key, MAP_KV_LEN);   key[MAP_KV_LEN] = '\0';
            memcpy(val, p->value, MAP_KV_LEN); val[MAP_KV_LEN] = '\0';
            (void)Entity_ApplySpawnKey(e, key, val);
            /* `name` needs the object's string table, which the entity lane lacks. */
            if (field_is(key, "name") && w->object != NULL)
                Entity_SetInt(e, ENTITY_O_STRING_INDEX / 4u,
                              Object_StringIndex(w->object, val));
        }
        local.spawned++;

        if (poly) {
            (void)run_named(w, slot, "GenericPolyobj", &local);
            if (Entity_IsLive(pool, slot))
                (void)run_named(w, slot, type[0] != '\0' ? type : "def_polyobj", &local);
            if (Entity_IsLive(pool, slot)) {
                Entity_OrFlags(e, ENTITY_FLAG_POLYOBJ);
                /* PINNED order: a filtered polyobj still runs its services (they set
                 * up the geometry) and is destroyed afterwards. */
                if (!actor_allowed(map, wa, &f)) {
                    World_DestroyActor(w, pool, slot);
                    local.filtered++;
                } else if (g_poly_claim != NULL) {
                    (void)g_poly_claim(slot);      /* InitializeServerPolyobjData */
                }
            }
        } else {
            (void)run_named(w, slot, type, &local);
        }
    }
    local.startSpots = g_spot_count;

    if ((flags & WORLD_SPAWN_NO_POST) == 0u) {
        (void)run_named(w, 0, "common_post", &local);
        run_level_service(w, level, "_post", "default_post", &local);
    }

    if (stats != NULL) *stats = local;
    return local.spawned;
}

int World_PickStartSpot(WorldStartSpot *out)
{
    int first, i, n;

    memset(out, 0, sizeof *out);
    if (g_spot_count < 1) return 0;
    /* PORT: retail feeds rand() through a float expression the decompiler lost and
     * keeps the low byte; the port keeps the low byte of rand() itself. */
    first = (int)(PcodePrims_Rand() & 0xffu) % g_spot_count;
    for (n = 0, i = first; n < g_spot_count && g_spots[i].used; n++)
        i = (i + 1) % g_spot_count;
    if (n == g_spot_count)
        for (n = 0; n < g_spot_count; n++) g_spots[n].used = 0;
    g_spots[i].used = 1;
    *out = g_spots[i];
    return g_spot_count;
}

void World_LevelNameFromPath(const char *path, char out[WORLD_LEVEL_NAME])
{
    const char *b = path, *p;
    int n = 0;

    for (p = path; p != NULL && *p != '\0'; p++)
        if (*p == '\\' || *p == '/') b = p + 1;
    for (; b != NULL && *b != '\0' && *b != '.' && n < WORLD_LEVEL_NAME - 1; b++)
        out[n++] = (char)((*b >= 'a' && *b <= 'z') ? *b - 32 : *b);
    out[n] = '\0';
}
