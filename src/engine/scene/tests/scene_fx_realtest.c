/*
 * scene_fx_realtest.c - the effects of actors (actor_fx.c), with the animations of the game.
 *
 * Provenance: original.
 *
 *   scene_fx_realtest <MAPS.VPK> <TNP.VPK>
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "scene.h"
#include "actor_fx.h"
#include "entity.h"
#include "map.h"
#include "pal.h"
#include "resource.h"
#include "seq/seq.h"
#include "tex.h"
#include "../render/particle.h"
#include "../render/sprite/sprite.h"
#include "../zone/zone.h"

#define W 320
#define H 200
#define DT (1.0f / 32.0f)

static int failures, checks;
#define CHECK(cond, name) \
    do { checks++; if (!(cond)) { failures++; printf("FAIL: %s\n", name); } } while (0)

static Ren_ParticlePool g_particles;
static int              g_lines;

static void line(void *user, const float a[3], const float b[3], int color, uint32_t flags)
{
    (void)user; (void)a; (void)b; (void)flags;
    g_lines += color >= 0xa4 && color < 0xb0;
}

static Scene_FxActor actor(int effect, float p0, float p1, float p2, float p3, float p4)
{
    Scene_FxActor a;

    memset(&a, 0, sizeof a);
    a.slot = 5; a.effect = effect;
    a.at[0] = 100.0f; a.at[1] = 200.0f; a.at[2] = 300.0f;
    a.radius = 20.0f; a.height = 60.0f; a.centre = 0.5f; a.hscale = a.vscale = 1.0f;
    a.p[0] = p0; a.p[1] = p1; a.p[2] = p2; a.p[3] = p3; a.p[4] = p4;
    a.frame = 1238; a.type = SPRITE_TYPE_CAMERA;
    return a;
}

/* `n` frames of an actor that moves `step` along x in each; returns the sprites there are. */
static int frames(Scene_FxActor *a, int n, float step)
{
    for (; n > 0; n--) {
        a->at[0] += step;
        a->vel[0] = step / DT;
        Scene_FxBegin(DT, &g_particles, line, NULL);
        if (a->effect != 0)
            Scene_FxRun(a);
        Scene_FxSeen(a->slot, a->at);
        Scene_FxStep();
    }
    return Scene_FxCount();
}

static void fresh(void)
{
    Scene_FxReset();
    Ren_ParticleInit(&g_particles);
    g_lines = 0;
}

/* In the list order of the scripts, with numbers a script gives them. */
static void every_one(void)
{
    static const struct { int effect; float p[5]; float step; int least, most, dots, lines; } want[] = {
        { 6, { 3, 0, 0, 40, 0 }, 0, 0, 0, 1, 0 },       { 8, { 520, 519, 1, 300, 0 }, 0, 16, 16, 0, 0 },
        { 10, { 34, 1, 3, 80, 0 }, 0, 3, 48, 0, 0 },    { 16, { 180, 0, 0, 0, 0 }, 0, 9, 10, 0, 0 },
        { 17, { 293, 140, 0, 0, 0 }, 20, 40, 60, 0, 0 },{ 18, { 271, 290, 0, 0, 7 }, 0, 14, 60, 0, 0 },
        { 19, { 293, 2, 0, 0, 0 }, 0, 24, 32, 0, 0 },   { 20, { 279, 7, 0, 0, 0 }, 0, 7, 7, 0, 0 },
        { 21, { 610, 1, 0, 0, 0 }, 0, 1, 1, 0, 0 },     { 22, { 46, 290, 1, 0, 0 }, 0, 1, 20, 0, 0 },
        { 23, { 281, 12, 0, 0, 0 }, 40, 10, 30, 0, 0 }, { 24, { 507, 508, 0, 0, 0 }, 0, 0, 6, 0, 0 },
        { 25, { 272, 0, 0, 0, 0 }, 0, 1, 16, 0, 0 },    { 28, { 518, 517, 5, 0, 0 }, 30, 1, 16, 0, 0 },
        { 30, { 37, 38, 3, 0, 0 }, 0, 7, 7, 0, 0 },     { 31, { 156, 0, 40, 0, 0 }, 0, 16, 20, 0, 0 },
        { 32, { 400, 300, 300, 20, 0 }, 0, 0, 0, 0, 40 },{ 33, { 0, 0, 0, 0, 0 }, 10, 0, 0, 1, 0 },
        { 34, { 270, 1, 0, 40, 0 }, 0, 10, 14, 1, 0 },  { 36, { 277, 50, 40, 100, 0 }, 0, 4, 12, 0, 0 },
        { 37, { 270, 8, 0, 30, 0 }, 0, 24, 24, 1, 0 },  { 51, { 484, 485, 1, 300, 0 }, 0, 16, 16, 0, 0 },
        { 53, { 112, 3, 0, 40, 0 }, 0, 1, 1, 1, 0 },    { 54, { 341, 1, 0, 0, 0 }, 20, 4, 6, 1, 0 },
        { 56, { 28, 0, 25, 0.132f, 0 }, 20, 24, 40, 0, 0 }, { 58, { 290, 2, 500, 500, 0 }, 0, 24, 32, 0, 0 }
    };
    size_t i;

    for (i = 0; i < sizeof want / sizeof want[0]; i++) {
        const float  *p = want[i].p;
        Scene_FxActor a = actor(want[i].effect, p[0], p[1], p[2], p[3], p[4]);
        int           n, dots;

        fresh();
        n = frames(&a, 16, want[i].step);
        dots = Ren_ParticleActiveCount(&g_particles);
        checks++;
        if (n < want[i].least || n > want[i].most || (dots > 0) != want[i].dots ||
            g_lines != want[i].lines * 16) {
            failures++;
            printf("FAIL: effect %d: %d sprites, %d dots, %d lines\n", want[i].effect, n, dots, g_lines);
        }
        a.effect = 0;                     /* and nothing stays for good */
        n = frames(&a, 32 * 6, 0.0f);
        checks++;
        if (n != 0) {
            failures++;
            printf("FAIL: effect %d leaves %d sprites\n", want[i].effect, n);
        }
    }
}

static int differ(const uint8_t *a, const uint8_t *b)
{
    int i, n = 0;
    for (i = 0; i < W * H; i++) n += a[i] != b[i];
    return n;
}

static void in_a_picture(void)
{
    static EntityPool  pool;
    static uint8_t     before[W * H], with[W * H], after[W * H];
    const Scene_Camera cam = { { 4240.0f, -260.0f, -806.0f }, 180.0f, -80.0f, 0.0f, 0.0f };
    Map               *map = Map_Load("MAPS\\COMPANY.VBM");
    Entity            *e;
    float              t = 1.0f;
    int                n, i;

    CHECK(map != NULL, "the map loads");
    if (map == NULL)
        return;
    map->dimmerCount = 0;                 /* the bridge would glow */
    EntityPool_Init(&pool);
    Scene_SetParticles(&g_particles);
    Scene_RunPictures(1.0f);              /* the liquids stand still from here */
    e = Entity_At(&pool, 7);
#define LOOK(fb) (void)Scene_RenderMapToIndex8Entities(map, W, H, fb, &n, &cam, NULL, 0, &pool, NULL)
    Scene_SetAnimTime(t);
    LOOK(before);
    /* the beam of the mounted laser: its actor is not drawn, flag 0x20 */
    Entity_SetOrigin(e, 4300.0f, -330.0f, -1170.0f);
    Entity_SetRaw(e, 0x11cu / 4u, 0x80040020u);
    Entity_SetInt(e, ENTITY_O_STATE / 4u, 279);
    Entity_SetFloat(e, 0x9cu / 4u, 1.57f);
    Entity_SetFloat(e, 0x124u / 4u, 1.0f);
    Entity_SetFloat(e, 0x128u / 4u, 1.0f);
    Entity_SetFloat(e, 0xdcu / 4u, 16.0f);
    Entity_SetFloat(e, 0x178u / 4u, 279.0f);
    Entity_SetFloat(e, 0x17cu / 4u, 5.0f);
    Entity_SetFloat(e, 0x18cu / 4u, 20.0f);
    for (i = 0; i < 4; i++) {
        Scene_SetAnimTime(t += DT);
        LOOK(with);
    }
    n = differ(before, with);
    printf("beam: %d pixels\n", n);
    CHECK(n > 100 && Scene_FxCount() == 5, "a beam is on the picture");
    LOOK(after);
    CHECK(differ(with, after) == 0, "the game stands still and so does it");
    Entity_SetRaw(e, 0x11cu / 4u, 0u);
    Scene_SetAnimTime(t += DT);
    LOOK(after);
    CHECK(differ(before, after) == 0 && Scene_FxCount() == 0, "and is gone with its actor");
    Scene_SetParticles(NULL);
    Scene_FlushMungeCache();
    Map_Free(map);
}

int main(int argc, char **argv)
{
    Scene_FxActor a;
    int           i, n;

    if (argc < 3) {
        printf("usage: %s MAPS.VPK TNP.VPK\n", argv[0]);
        return 2;
    }
    PAL_Init();
    if (Resource_Init(argv[1]) != RESOURCE_OK || Resource_Mount(argv[2]) < 0 ||
        Zone_Create("main", 16u << 20) == NULL || Tex_Init() != TEX_OK || Seq_Init() != SEQ_OK) {
        printf("FAIL: no packs, zone, tables or animations\n");
        return 1;
    }
    every_one();

    /* the beam: every 32 units along the yaw, in the actor's frame */
    fresh();
    a = actor(20, 279.0f, 4.0f, 0.0f, 0.0f, 0.0f);
    a.yaw = 1.5707964f;
    (void)frames(&a, 1, 0.0f);
    for (i = n = 0; i < SCENE_FX_PUFFS; i++) {
        const Scene_FxPuff *p = Scene_FxPuffAt(i);

        n += p->used && fabsf(p->at[0] - 100.0f) < 0.01f && p->frame == 1238 &&
             fabsf(fmodf(p->at[1] - 200.0f, 32.0f)) < 0.01f && p->at[1] < 297.0f;
    }
    CHECK(n == 4, "a beam in a row");
    a.p[1] = 0.0f;
    CHECK(frames(&a, 1, 0.0f) == 0, "of no length");

    fresh();
    a = actor(18, 271.0f, 290.0f, 0.0f, 0.0f, 8.0f);         /* 8 long: retail's makes no smoke */
    CHECK(frames(&a, 1, 0.0f) == 16, "a flame, and its glow");
    fresh();
    Scene_FxThrift(1);
    CHECK(frames(&a, 1, 0.0f) == 12, "with half the glow");
    Scene_FxThrift(0);

    /* a trail needs a way: none for an actor that is new, stands, or was put elsewhere */
    fresh();
    a = actor(23, 281.0f, 12.0f, 0.0f, 0.0f, 0.0f);
    CHECK(frames(&a, 1, 30.0f) == 0, "none for a new one");
    CHECK(frames(&a, 1, 0.0f) == 0, "none for one that stands");
    CHECK(frames(&a, 1, 2000.0f) != 0, "but for one as fast as that");
    fresh();
    (void)frames(&a, 1, 0.0f);
    a.at[1] += 200.0f;
    CHECK(frames(&a, 1, 0.0f) == 0, "none for one that was put elsewhere");
    CHECK(frames(&a, 1, 48.0f) == 6, "48 units at 12: six streaks");

    /* a count is one for each number below it */
    fresh();
    a = actor(8, 520.0f, 519.0f, 2.5f, 300.0f, 0.0f);
    CHECK(frames(&a, 1, 0.0f) == 3, "two and a half pieces are three");
    fresh();
    a = actor(10, 34.0f, 1.0f, 1.5f, 0.0f, 0.0f);
    CHECK(frames(&a, 1, 0.0f) == 2, "one and a half explosions two");

    /* the ring: once for an actor, but the next in its slot has one too */
    fresh();
    a = actor(30, 37.0f, 38.0f, 1.0f, 0.0f, 0.0f);
    CHECK(frames(&a, 2, 0.0f) == 7, "one ring");
    a.at[1] += 300.0f;
    CHECK(frames(&a, 1, 0.0f) == 14, "the next actor's");

    /* never more than there is room for, and still well */
    fresh();
    a = actor(19, 293.0f, 100.0f, 0.0f, 0.0f, 0.0f);
    CHECK(frames(&a, 5, 0.0f) == SCENE_FX_PUFFS, "128 at most");
    a = actor(19, 99999.0f, 5.0f, 0.0f, 0.0f, 0.0f);
    fresh();
    CHECK(frames(&a, 5, 0.0f) == 0, "an animation that does not exist");
    a = actor(60, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f);
    CHECK(frames(&a, 5, 9.0f) == 0, "an effect nobody uses");
    fresh();

    in_a_picture();
    Tex_Shutdown();
    printf("scene_fx_realtest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
