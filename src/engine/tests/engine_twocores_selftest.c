/*
 * engine_twocores_selftest.c - the game with and without a second processor: the same pictures.
 *
 * Two processes play the same script on several maps with the whole engine except engine_main.c;
 * one of them has a helper thread (pal/common/jobs.c built with -DPAL_JOBS_PTHREAD). They hash every
 * picture, at a moment when that takes no waiting: two of them are to be in the making at once. So
 * PAL_Video_Update, PAL_Video_UpdateAfter, PAL_Video_GetFramebuffer and Scene_RowBand are wrapped
 * (-Wl,--wrap=).
 *
 * Usage: engine_twocores_selftest TNP.VPK MAPS.VPK      writes TWOCORES.* here
 *
 * Provenance: original.
 */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "config/config.h"
#include "engine_frame.h"
#include "engine_level.h"
#include "engine_players.h"
#include "engine_script.h"
#include "engine_subsystems.h"
#include "pal.h"
#include "../pal/common/jobs.h"
#include "scene/scene.h"
#include "world/world.h"

#define FRAMES 260

/* Places with see-through faces that glow, liquids, many sprites, shadows and shots; and one with
 * so little memory that textures are thrown out and loaded again all the time. The last ones bake
 * as the 3DS does (bake: SCENE_BAKE_BUDGET). */
static const struct { const char *map, *warp, *zone; unsigned bake; } k_run[] = {
    { "COMPANY", "881 -64 17 -117", "16", 0 }, { "BAMC", "338 -729 -187 45", "16", 0 },
    { "MISSION", "1116 612 470 90", "16", 0 }, { "MISSION", "-1056 832 10 120", "16", 0 },
    { "PRISON", "425 -84 -135 63", "6", 0 }, { "SEWER", "7088 -3184 1 0", "16", 0 },
    { "COMPANY", "881 -64 17 -117", "16", 65536 }, { "MISSION", "1116 612 470 90", "16", 65536 } };
#define RUNS ((int)(sizeof k_run / sizeof k_run[0]))

pal_result __real_PAL_Video_GetFramebuffer(uint8_t **p, int *stride, int *h);
pal_result __wrap_PAL_Video_GetFramebuffer(uint8_t **p, int *stride, int *h)
{
    jobs_wait();                            /* as the backends with a second processor do */
    return __real_PAL_Video_GetFramebuffer(p, stride, h);
}

/* The helper is slow over what is drawn over the world: that goes on during the next picture's
 * world then, and longer, for as long as it may. */
static __thread int t_slow;
void __real_Scene_RowBand(int row, int band);
void __wrap_Scene_RowBand(int row, int band)
{
    if (t_slow)
        usleep(1200);
    __real_Scene_RowBand(row, band);
}

static void *helper(void *unused)
{
    t_slow = 1;
    jobs_run();
    return unused;
}

static uint32_t hash(uint32_t h, const uint8_t *p, size_t n)
{
    while (n-- > 0)
        h = (h ^ *p++) * 16777619u;
    return h;
}

/* Hashes by frame; 0 = nobody saw it. An unfinished picture (PAL_Video_UpdateAfter) is there when the
 * next one is handed over, which calls PAL_Video_Update in between. */
static uint32_t g_shot[FRAMES + 1];
static int      g_frame, g_handing, g_unseen;     /* g_unseen: the frame of such a picture, or 0 */

static void look(int frame)
{
    uint8_t *px;
    int      stride, h;

    if (__real_PAL_Video_GetFramebuffer(&px, &stride, &h) == PAL_OK)
        g_shot[frame] = hash(2166136261u, px, (size_t)stride * (size_t)h) | 1u;
}

void __real_PAL_Video_Update(void);
void __wrap_PAL_Video_Update(void)
{
    if (!g_handing)
        look(g_frame);
    else if (g_unseen != 0)
        look(g_unseen);
    g_unseen = 0;
    __real_PAL_Video_Update();
}

void __real_PAL_Video_UpdateAfter(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx);
void __wrap_PAL_Video_UpdateAfter(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx)
{
    g_handing = 1;
    __real_PAL_Video_UpdateAfter(fn, n, last, ctx);
    g_handing = 0;
    g_unseen = g_frame;
}

/* One process. */
static int play(const char *tnp, const char *maps, int run, int two)
{
    char      map[64];
    char     *args[] = { "t", "--vpk", (char *)tnp, "--vpk", (char *)maps, "--map", map,
                        "--zone-mb", (char *)k_run[run].zone, NULL };
    int       n;
    char      name[32];
    FILE     *f;
    pthread_t thread;

    snprintf(map, sizeof map, "MAPS\\%s.VBM", k_run[run].map);
    snprintf(name, sizeof name, "TWOCORES.%d", 8 + two);
    f = fopen(name, "wb");
    if (f == NULL)
        return 2;
    fprintf(f, "3 warp %s\n", k_run[run].warp);
    fprintf(f, "40 down a\n60 down ctrl\n200 up ctrl\n");
    fclose(f);
    if (two) {
        jobs_start();
        if (pthread_create(&thread, NULL, helper, NULL) != 0)
            return 2;
    }
    if (Config_Load(9, args) != CONFIG_OK || PAL_Init() != PAL_OK || Engine_InitSubsystems() != ENGINE_OK)
        return 2;
    EngineLevel_Init();
    EnginePlayers_Init();
    if (Engine_SpawnWorldEntities() <= 0 || !EngineScript_Load(name))
        return 2;
    Engine_SetFixedStep(1.0 / 30.0);
    Scene_SetBakeBudget(k_run[run].bake);
    for (g_frame = 1; g_frame <= FRAMES; g_frame++)
        Engine_Frame();
    jobs_wait();
    if (g_unseen != 0)
        look(g_unseen);
    if (PAL_Jobs_Helper() != two)
        return 2;
    EnginePlayers_Shutdown();
    EngineLevel_Shutdown();
    Engine_ShutdownSubsystems();
    if (two) {
        jobs_wait();
        jobs_quit();
        pthread_join(thread, NULL);
    }
    (void)remove(name);
    snprintf(name, sizeof name, "TWOCORES.%d", two);
    f = fopen(name, "wb");
    n = f != NULL && fwrite(g_shot, sizeof g_shot, 1, f) == 1;
    if (!n)
        return 2;
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    int run, two, checks = 0, fails = 0;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        printf("SKIP: no packs given\n");
        return 0;
    }
    for (run = 0; run < RUNS; run++) {
        static uint32_t shot[2][FRAMES + 1];
        int             i, ran = 0, kinds = 0, both = 0, off = 0;

        for (two = 0; two < 2; two++) {
            char        name[32];
            int         status = -1;
            FILE       *f;
            const pid_t child = fork();

            if (child == 0)
                (void)alarm(100);           /* two that wait for each other: a failure, too */
            if (child == 0)
                _exit(play(argv[1], argv[2], run, two));
            snprintf(name, sizeof name, "TWOCORES.%d", two);
            if (child > 0 && waitpid(child, &status, 0) == child && status == 0 &&
                (f = fopen(name, "rb")) != NULL) {
                ran += fread(shot[two], sizeof shot[two], 1, f) == 1;
                fclose(f);
                (void)remove(name);
            }
        }
        checks += 4;
        if (ran != 2) {
            fails++;
            printf("FAIL %s: did not run\n", k_run[run].map);
            continue;
        }
        for (i = 1; i <= FRAMES; i++) {
            if (shot[0][i] == 0u || shot[1][i] == 0u)
                continue;
            both++;
            kinds += shot[0][i] != shot[0][i - 1];
            if (shot[0][i] != shot[1][i] && off++ < 5)
                printf("FAIL %s: frame %d differs\n", k_run[run].map, i);
        }
        fails += off != 0;
        if (both < FRAMES * 9 / 10) {
            fails++;
            printf("FAIL %s: only %d pictures to compare\n", k_run[run].map, both);
        }
        if (kinds < FRAMES / 2) {
            fails++;
            printf("FAIL %s: hardly a picture changed (%d)\n", k_run[run].map, kinds);
        }
        printf("%s: %d pictures, %d differ\n", k_run[run].map, both, off);
    }
    printf("engine_twocores_selftest: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
