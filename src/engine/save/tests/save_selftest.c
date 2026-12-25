/*
 * save_selftest.c — saved games against the real packs, the whole engine linked except
 * engine_main.c (built like tests/engine_level_selftest.c). Writes into Save/ in the
 * current directory. The parts that must survive hostile input are meant to be run under
 * -fsanitize=address,undefined.
 *
 * Usage: save_selftest TNP.VPK MAPS.VPK [rounds]
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config/config.h"
#include "console/console.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_subsystems.h"
#include "entity/entity.h"
#include "menu/menu.h"
#include "resource/resource.h"
#include "save/save.h"
#include "world/world.h"
#include "world/world_effects.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static World      *W;
static EntityPool *P;
static int         g_marked;            /* an actor of COMPANY with a mark on it */
static int g_player(void) { return Engine_FindPlayerSlot(); }

static uint32_t rnd(void)                   /* repeatable, and not the game's stream */
{
    static uint32_t s = 2463534242u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

static void frames(int n)
{
    while (n-- > 0) {
        EngineLevel_Frame();
        if (!EngineLevel_IsFrozen()) {
            Engine_RunPlayerThink(1.0f / 30.0f);
            World_Tick(W, 1.0f / 30.0f);
            WorldEffects_Tick(1.0f / 30.0f);
        }
    }
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE    *f = fopen(path, "rb");
    uint8_t *b;

    *size = 0;
    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    b = malloc(*size + 1u);
    if (fread(b, 1, *size, f) != *size)
        *size = 0;
    fclose(f);
    return b;
}

static void write_file(const char *path, const uint8_t *b, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        fwrite(b, 1, n, f);
        fclose(f);
    }
}

static void put32(uint8_t *b, uint32_t v)
{ b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }

/* Make the checksums right again, so that the damage reaches the parser. */
static void reseal(uint8_t *b, size_t n)
{
    put32(b + 8, (uint32_t)(n - SAVE_HEADER_BYTES));
    put32(b + 12, Save_Crc32(0u, b + SAVE_HEADER_BYTES, n - SAVE_HEADER_BYTES));
    put32(b + SAVE_HEADER_BYTES - 4, Save_Crc32(0u, b, SAVE_HEADER_BYTES - 4u));
}

static SaveResult parse(const uint8_t *b, size_t n)
{
    uint8_t   *exact = malloc(n > 0u ? n : 1u);     /* reads past the end are seen */
    SaveGame  *g = NULL;
    SaveResult r;

    memcpy(exact, b, n);
    r = Save_Parse(exact, n, W->object, P, &g);
    CHECK((r == SAVE_OK) == (g != NULL));
    free(exact);
    Save_GameFree(g);
    return r;
}

static void test_damage(int rounds)
{
    size_t   n, i;
    uint8_t *b = read_file("Save/TNPSAVE1.SAV", &n), *c;
    int      r, bad = 0, passed = 0;

    CHECK(b != NULL && n > 100000u);
    if (b == NULL)
        return;
    c = malloc(n + 64u);
    CHECK(Save_Crc32(0u, "123456789", 9u) == 0xcbf43926u);
    CHECK(parse(b, n) == SAVE_OK);

    for (i = 0; i <= SAVE_HEADER_BYTES + 64u; i++)
        bad += parse(b, i) == SAVE_OK;
    for (i = 0; i < (size_t)rounds; i++)
        bad += parse(b, rnd() % n) == SAVE_OK;
    bad += parse(b, n - 1u) == SAVE_OK;
    CHECK(bad == 0);                        /* no truncation is accepted */

    /* Truncated, but with checksums that agree: the parser itself has to notice. */
    for (r = 0, bad = 0; r < rounds; r++) {
        size_t cut = SAVE_HEADER_BYTES + rnd() % (n - SAVE_HEADER_BYTES);
        memcpy(c, b, cut);
        reseal(c, cut);
        bad += parse(c, cut) == SAVE_OK;
    }
    CHECK(bad == 0);

    for (r = 0, bad = 0; r < rounds; r++) {
        int k = 1 + (int)(rnd() % 8u);
        memcpy(c, b, n);
        while (k-- > 0)
            c[rnd() % n] ^= (uint8_t)(1u + rnd() % 255u);
        bad += memcmp(b, c, n) != 0 && parse(c, n) == SAVE_OK;
    }
    CHECK(bad == 0);                        /* no altered byte is accepted */

    for (r = 0; r < rounds; r++) {
        int k = 1 + (int)(rnd() % 24u);
        memcpy(c, b, n);
        while (k-- > 0)                     /* half of it where the counts and names are */
            c[SAVE_HEADER_BYTES + rnd() % ((rnd() & 1u) != 0u ? 4096u : n - SAVE_HEADER_BYTES)] =
                (uint8_t)((rnd() & 1u) != 0u ? 0xffu : rnd());
        reseal(c, n);
        passed += parse(c, n) == SAVE_OK;
    }
    printf("  resealed damage: %d of %d still parse\n", passed, rounds);

    memcpy(c, b, n);
    c[4]++;
    CHECK(parse(c, n) == SAVE_WRONG_VERSION);
    memcpy(c, b, n);
    c[16] ^= 1u;                            /* other scripts */
    reseal(c, n);
    CHECK(parse(c, n) == SAVE_WRONG_VERSION);

    /* A damaged file on disk: the player is told, the game goes on. */
    write_file("Save/TNPSAVE2.SAV", b, n / 2u);
    {
        float t = World_Time(W);
        Console_StuffCmd("loadgame 2", 0);
        frames(1);
        CHECK(World_Time(W) > t && !EngineLevel_IsFrozen() && Engine_FindPlayerSlot() >= 0);
        Console_StuffCmd("loadgame 7", 0);
        frames(1);
        CHECK(!EngineLevel_IsFrozen() && Engine_FindPlayerSlot() >= 0);
    }
    free(b);
    free(c);
}

static void test_write(void)
{
    SaveInfo info;
    size_t   n1, n2;
    uint8_t *a, *b;
    SaveGame *g = NULL;

    CHECK(!Save_Describe(3, &info));
    Console_StuffCmd("savegame 3 \"The Company\"", 0);
    frames(1);
    CHECK(Save_Describe(3, &info) && strcmp(info.description, "The Company") == 0);
    CHECK(strcmp(info.level, Engine_LevelName()) == 0);
    a = read_file("Save/TNPSAVE3.SAV", &n1);

    /* What was read is what was written: writing it again gives the same bytes. */
    CHECK(Save_Read(3, W->object, P, &g) == SAVE_OK);
    CHECK(g != NULL && Save_Write(4, g, W->object) == SAVE_OK);
    Save_GameFree(g);
    b = read_file("Save/TNPSAVE4.SAV", &n2);
    CHECK(a != NULL && b != NULL && n1 == n2 && memcmp(a, b, n1) == 0);
    free(b);

    /* A save that cannot be written leaves the old one alone. */
    CHECK(mkdir("Save/TNPSAVE3.TMP", 0755) == 0);
    frames(3);
    Console_StuffCmd("savegame 3 other", 0);
    frames(1);
    b = read_file("Save/TNPSAVE3.SAV", &n2);
    CHECK(b != NULL && n1 == n2 && memcmp(a, b, n1) == 0);
    rmdir("Save/TNPSAVE3.TMP");
    free(a);
    free(b);

    /* Slots outside 1..9 and malformed commands do nothing. */
    Console_StuffCmd("savegame 0 x;savegame 12 x;savegame 5;loadgame;loadgame x", 0);
    frames(1);
    CHECK(access("Save/TNPSAVE0.SAV", F_OK) != 0 && access("Save/TNPSAVE5.SAV", F_OK) != 0);
}

/* A pack holding one map whose header is fine and whose body is not. */
static void broken_pack(void)
{
    uint8_t b[48 + 0x200 + 64];

    memset(b, 0, sizeof b);
    b[34] = 0x1a; memcpy(b + 35, "VPK", 3); b[38] = 1;
    put32(b + 40, 48 + 0x200); put32(b + 44, 64);
    memcpy(b + 48, "VBM ", 4); b[48 + 4] = 10;
    memset(b + 48 + 0x18, 0xee, 0x40);
    put32(b + 48 + 0x14, 0);                    /* no key-values: any game may play it */
    memcpy(b + 48 + 0x200, "MAPS\\BROKEN.VBM", 15);
    put32(b + 48 + 0x200 + 56, 48); put32(b + 48 + 0x200 + 60, 0x200);
    write_file("broken.vpk", b, sizeof b);
}

/* The slot's file with its level renamed. */
static void rename_level(int from, int to, const char *level)
{
    SaveGame *g = NULL;

    CHECK(Save_Read(from, W->object, P, &g) == SAVE_OK);
    if (g == NULL)
        return;
    memset(g->current->name, 0, sizeof g->current->name);
    strcpy(g->current->name, level);
    CHECK(Save_Write(to, g, W->object) == SAVE_OK);
    Save_GameFree(g);
}

/* The map turns out to be unusable after the old one is gone: the game comes back. */
static void test_unusable_map(void)
{
    int   slot = Engine_FindPlayerSlot(), live = (int)EntityPool_LiveCount(P);
    float t = World_Time(W);

    broken_pack();
    CHECK(Resource_Mount("broken.vpk") == RESOURCE_OK);
    CHECK(EnginePlayers_LevelAvailable("BROKEN"));
    Console_StuffCmd("savegame 6 good", 0);
    EngineLevel_Frame();
    rename_level(6, 7, "BROKEN");
    live = (int)EntityPool_LiveCount(P);
    W->vm.globals[202].tag = (uint8_t)PCV_INT; W->vm.globals[202].v.i = 31;
    EnginePlayers_Table()->p[0].score = 12;
    Console_StuffCmd("loadgame 7", 0);
    EngineLevel_Frame();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "PRISON") && EngineLevel_InGame());
    CHECK(!Menu_IsOpen() && Engine_FindPlayerSlot() == slot && World_Time(W) == t);
    CHECK((int)EntityPool_LiveCount(P) == live && W->vm.globals[202].v.i == 31);
    CHECK(EnginePlayers_Table()->p[0].score == 12);
    frames(5);
    CHECK(World_Time(W) > t && World_FaultCount(W) == 0u);
    /* The visited level and the respawn snapshot are still there. */
    Console_StuffCmd("reload", 0);
    frames(3);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "PRISON") && EngineLevel_InGame());
    W->vm.globals[202].v.i = 0;
    Console_StuffCmd("WARPTO company", 0);
    EngineLevel_Frame();
    CHECK(World_Time(W) > 0.9f && Entity_GetInt(Entity_At(P, g_marked), 0x3c / 4) == 0x5a5a);
    Console_StuffCmd("WARPTO prison", 0);
    frames(3);
}

/* Save and load beside a level change: neither takes its place. */
static void test_with_exit(void)
{
    SaveInfo info;

    EngineLevel_OfferGoto("COMPANY");
    EngineLevel_Accept();
    Console_StuffCmd("quickload", 0);
    EngineLevel_Frame();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY"));
    EngineLevel_OfferGoto("PRISON");
    EngineLevel_Accept();
    Console_StuffCmd("savegame 8 leaving", 0);
    EngineLevel_Frame();
    CHECK(EngineLevel_SameName(Engine_LevelName(), "PRISON"));
    CHECK(Save_Describe(8, &info) && strcmp(info.level, "COMPANY") == 0);
    EngineLevel_OfferGoto("COMPANY");           /* an offer not answered yet stays */
    Console_StuffCmd("savegame 8 thinking", 0);
    EngineLevel_Frame();
    CHECK(EngineLevel_State() == ENGINE_LEVEL_GOTO && Save_Describe(8, &info) &&
          strcmp(info.level, "PRISON") == 0);
    EngineLevel_Cancel();
}

static void test_rules(void)
{
    static const char *const r[3] = { "rule_skill", "rule_friendlyfire", "rule_timelimit" };
    float v = -1.0f;
    int   i;

    for (i = 0; i < 3; i++) (void)Console_SetFloat(Console_FindVariable(r[i]), i == 2 ? 30.0f : 1.0f);
    Console_StuffCmd("savegame 5 rules", 0);
    EngineLevel_Frame();
    for (i = 0; i < 3; i++) (void)Console_SetFloat(Console_FindVariable(r[i]), 0.0f);
    frames(2);
    Console_StuffCmd("loadgame 5", 0);
    EngineLevel_Frame();
    CHECK(Console_GetFloat(r[0], 9) == 1.0f && Console_GetFloat(r[1], 9) == 1.0f &&
          Console_GetFloat(r[2], 9) == 30.0f);
    CHECK(World_GetNatural(W, "rule_skill", &v) && v == 1.0f);  /* the scripts see it at once */
    (void)Console_SetFloat(Console_FindVariable(r[2]), 0.0f);
}

/* Offset of these bytes in the file, or 0. */
static size_t find(const uint8_t *b, size_t n, const void *what, size_t k)
{
    size_t i;
    for (i = 0; i + k <= n; i++)
        if (memcmp(b + i, what, k) == 0)
            return i;
    return 0;
}

/* Files that are whole and still not a game. */
static void test_unsound(void)
{
    static char   text[SAVE_RULES + 20][256];
    const float   p1[4] = { 1234.5f, 2345.5f, 3456.5f, 4567.5f }, p2[4] = { 9.25f, 8.25f, 7.25f, 6.25f };
    PcodeObject   other = *W->object;
    uint8_t      *b, *c, *blob;
    size_t        n, a1, a2;
    SaveGame     *g = NULL;
    struct stat   st;
    int           i;

    CHECK(World_PostMessage(W, g_player(), 6, p1[0], p1[1], p1[2], p1[3]));
    CHECK(World_PostMessage(W, g_player(), 6, p2[0], p2[1], p2[2], p2[3]));
    Console_StuffCmd("savegame 5 x", 0);
    EngineLevel_Frame();
    b = read_file("Save/TNPSAVE5.SAV", &n);
    c = malloc(n);
    a1 = find(b, n, p1, sizeof p1);
    a2 = find(b, n, p2, sizeof p2);
    CHECK(a1 > 6u && a2 > 6u && parse(b, n) == SAVE_OK);
    memcpy(c, b, n); memset(c + a1 + 16, 0, 4); reseal(c, n);
    CHECK(parse(c, n) == SAVE_CORRUPT);         /* a queued message marked unused */
    memcpy(c, b, n); memcpy(c + a2 - 6, c + a1 - 6, 2); reseal(c, n);
    CHECK(parse(c, n) == SAVE_CORRUPT);         /* the same entry twice */

    /* Same code and text, another table: the string ids mean something else. */
    blob = malloc(W->object->blobSize);
    memcpy(blob, W->object->blob, W->object->blobSize);
    blob[W->object->blobSize - 8u] ^= 1u;
    other.blob = blob;
    CHECK(Save_Parse(b, n, &other, P, &g) == SAVE_WRONG_VERSION && g == NULL);
    blob[W->object->blobSize - 8u] ^= 1u;       /* changed in place, same address */
    CHECK(Save_Parse(b, n, &other, P, &g) == SAVE_OK);
    Save_GameFree(g);
    CHECK(Save_Parse(b, n, NULL, P, &g) == SAVE_WRONG_VERSION && g == NULL);

    /* More text than there is room for is refused, and leaves the room as it was. */
    CHECK(Save_Read(5, W->object, P, &g) == SAVE_OK);
    for (i = 0; i < 20; i++) {
        memset(text[i], 'a' + i, 255u);
        g->globals[210 + i].tag = (uint8_t)PCV_STRING;
        g->globals[210 + i].v.s = text[i];
    }
    CHECK(Save_Write(4, g, W->object) == SAVE_OK);
    g->player = -1;
    for (i = 0; i < 20; i++) g->globals[210 + i].tag = (uint8_t)PCV_VOID;
    CHECK(Save_Write(3, g, W->object) == SAVE_OK);
    g->player = g_player();
    g->globals[210].tag = (uint8_t)PCV_STRING; g->globals[210].v.s = "one more name";
    CHECK(Save_Write(2, g, W->object) == SAVE_OK);
    Save_GameFree(g); g = NULL;
    CHECK(Save_Read(4, W->object, P, &g) == SAVE_NO_MEMORY && g == NULL);
    CHECK(Save_Read(3, W->object, P, &g) == SAVE_CORRUPT && g == NULL);     /* no player */
    CHECK(Save_Read(2, W->object, P, &g) == SAVE_OK && strcmp(g->globals[210].v.s, "one more name") == 0);
    Save_GameFree(g);

    /* A rename that fails leaves no half-written copy filling the disk. */
    (void)remove("Save/TNPSAVE4.SAV");
    CHECK(mkdir("Save/TNPSAVE4.SAV", 0755) == 0);
    Console_StuffCmd("savegame 4 x", 0);
    EngineLevel_Frame();
    CHECK(stat("Save/TNPSAVE4.TMP", &st) != 0);
    rmdir("Save/TNPSAVE4.SAV");

    /* A suspended process with no script object is a fault, not a crash. */
    {
        const PcodeObject *was = W->object;
        uint32_t           faults = World_FaultCount(W);
        WorldCoroutine    *co = &W->msg.co[WORLD_COROUTINE_MAX - 1];
        int                p = g_player(), pc = Entity_GetInt(Entity_At(P, p), 0x1b0 / 4);

        memset(co, 0, sizeof *co);
        co->owner = p + 1; co->frameDepth = 1;
        Entity_SetInt(Entity_At(P, p), 0x1b0 / 4, WORLD_COROUTINE_MAX);
        W->object = NULL;
        World_EnableMessagePump(W, 1);          /* as when the pack has no SCRIPTS.RPC */
        CHECK(World_PostMessage(W, p, 6, 0, 0, 0, 0));
        (void)World_PumpEntity(W, p);
        CHECK(World_FaultCount(W) > faults);
        W->object = was;
        World_EnableMessagePump(W, 1);
        co->owner = 0;
        Entity_SetInt(Entity_At(P, p), 0x1b0 / 4, pc);
        World_ResetStats(W);
    }
    free(b); free(c); free(blob);
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", "", "--vpk", "", "--map", "MAPS\\COMPANY.VBM", NULL };
    int   i;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    for (i = 1; i <= 9; i++) {
        char p[32];
        Save_Path(i, p);
        (void)remove(p);
    }
    args[2] = argv[1]; args[4] = argv[2];
    if (Config_Load(7, args) != CONFIG_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    W = Engine_World();
    P = Engine_EntityPool();
    CHECK(Engine_SpawnWorldEntities() > 0);
    EnginePlayers_OnPlayerSpawned(Engine_FindPlayerSlot());
    frames(30);
    test_write();
    /* A game that has been to three levels and holds a text no script has. */
    for (g_marked = 40; !Entity_IsLive(P, g_marked) || g_marked == g_player(); g_marked++) ;
    Entity_SetInt(Entity_At(P, g_marked), 0x3c / 4, 0x5a5a);
    Console_StuffCmd("WARPTO prison", 0);
    frames(20);
    test_unusable_map();
    test_with_exit();
    test_rules();
    test_unsound();
    Console_StuffCmd("WARPTO zoo", 0);
    frames(20);
    W->vm.globals[201].tag = (uint8_t)PCV_STRING;
    W->vm.globals[201].v.s = "a name nobody else has";
    Console_StuffCmd("savegame 1 fuzz", 0);
    frames(1);
    W->vm.globals[201].v.s = "";
    Console_StuffCmd("loadgame 1", 0);
    frames(1);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "ZOO"));
    CHECK(W->vm.globals[201].tag == (uint8_t)PCV_STRING &&
          strcmp(W->vm.globals[201].v.s, "a name nobody else has") == 0);
    Console_StuffCmd("WARPTO company", 0);  /* a level that only the save remembers */
    frames(30);
    CHECK(EngineLevel_SameName(Engine_LevelName(), "COMPANY") && World_FaultCount(W) == 0u);
    test_damage(argc > 3 ? atoi(argv[3]) : 200);
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    printf("save_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
