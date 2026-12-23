/*
 * save_selftest.c — saved games against the real packs, the whole engine linked except
 * engine_main.c (built like tests/engine_level_selftest.c). Writes TNPSAVE*.SAV into the
 * current directory. The parts that must survive hostile input are meant to be run under
 * -fsanitize=address,undefined.
 *
 * Usage: save_selftest TNP.VPK MAPS.VPK [rounds]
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
#include "save/save.h"
#include "world/world.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static World      *W;
static EntityPool *P;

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
    uint8_t *b = read_file("TNPSAVE1.SAV", &n), *c;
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
    write_file("TNPSAVE2.SAV", b, n / 2u);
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
    a = read_file("TNPSAVE3.SAV", &n1);

    /* What was read is what was written: writing it again gives the same bytes. */
    CHECK(Save_Read(3, W->object, P, &g) == SAVE_OK);
    CHECK(g != NULL && Save_Write(4, g, W->object) == SAVE_OK);
    Save_GameFree(g);
    b = read_file("TNPSAVE4.SAV", &n2);
    CHECK(a != NULL && b != NULL && n1 == n2 && memcmp(a, b, n1) == 0);
    free(b);

    /* A save that cannot be written leaves the old one alone. */
    CHECK(mkdir("TNPSAVE3.TMP", 0755) == 0);
    frames(3);
    Console_StuffCmd("savegame 3 other", 0);
    frames(1);
    b = read_file("TNPSAVE3.SAV", &n2);
    CHECK(b != NULL && n1 == n2 && memcmp(a, b, n1) == 0);
    rmdir("TNPSAVE3.TMP");
    free(a);
    free(b);

    /* Slots outside 1..9 and malformed commands do nothing. */
    Console_StuffCmd("savegame 0 x;savegame 12 x;savegame 5;loadgame;loadgame x", 0);
    frames(1);
    CHECK(access("TNPSAVE0.SAV", F_OK) != 0 && access("TNPSAVE5.SAV", F_OK) != 0);
}

int main(int argc, char **argv)
{
    char *args[] = { "t", "--vpk", "", "--vpk", "", "--map", "MAPS\\COMPANY.VBM", NULL };
    int   i;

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
    Console_StuffCmd("WARPTO prison", 0);
    frames(20);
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
