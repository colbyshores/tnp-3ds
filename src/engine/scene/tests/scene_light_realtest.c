/*
 * scene_light_realtest.c - glowing faces, moving lights, and what is left when they are gone.
 *
 * Provenance: original.
 *
 * Renders the bridge over the core of COMPANY, whose faces have the dimmer DIM_GLOW, and lights
 * it with an actor. The renderer bakes only what has changed, so the check is always the same:
 * the picture must equal the one baked from nothing in that state.
 *
 *   scene_light_realtest <MAPS.VPK> <TNP.VPK>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "entity.h"
#include "map.h"
#include "pal.h"
#include "resource.h"
#include "tex.h"
#include "../zone/zone.h"

#define W 320
#define H 200

static int failures, checks;
#define CHECK(cond, name) \
    do { checks++; if (!(cond)) { failures++; printf("FAIL: %s\n", name); } } while (0)

static Map       *g_map;
static EntityPool g_pool;

/* The picture from the surfaces the last look left, and one from new surfaces; 1 when they are
 * the same. */
static int look(uint8_t *fb)
{
    static uint8_t     fresh[W * H];
    const Scene_Camera cam = { { 4240.0f, -260.0f, -806.0f }, 180.0f, -80.0f, 0.0f, 0.0f };
    int                n;

    (void)Scene_RenderMapToIndex8Entities(g_map, W, H, fb, &n, &cam, NULL, 0, &g_pool, NULL);
    Scene_FlushMungeCache();
    (void)Scene_RenderMapToIndex8Entities(g_map, W, H, fresh, &n, &cam, NULL, 0, &g_pool, NULL);
    return memcmp(fb, fresh, W * H) == 0;
}

static int differ(const uint8_t *a, const uint8_t *b)
{
    int i, n = 0;
    for (i = 0; i < W * H; i++) n += a[i] != b[i];
    return n;
}

static void put_light(uint32_t flags, float x, float y, float z, uint32_t radius, uint32_t level)
{
    Entity *e = Entity_At(&g_pool, 7);

    Entity_SetOrigin(e, x, y, z);
    Entity_SetRaw(e, 0x11cu / 4u, 0x80000000u | flags);
    Entity_SetRaw(e, 0x14cu / 4u, radius);
    Entity_SetRaw(e, 0x150u / 4u, level);
}

int main(int argc, char **argv)
{
    static uint8_t dark[W * H], lit[W * H], other[W * H];
    int            i, n;

    if (argc < 3) {
        printf("usage: %s MAPS.VPK TNP.VPK\n", argv[0]);
        return 2;
    }
    PAL_Init();
    if (Resource_Init(argv[1]) != RESOURCE_OK || Resource_Mount(argv[2]) < 0 ||
        Zone_Create("main", 16u << 20) == NULL || Tex_Init() != TEX_OK ||
        (g_map = Map_Load("MAPS\\COMPANY.VBM")) == NULL) {
        printf("FAIL: no packs, zone, tables or map\n");
        return 1;
    }
    EntityPool_Init(&g_pool);
    CHECK(look(dark), "no light");

    /* a shotgun's flash: radius 100, which the renderer has as 96; colour in the high bytes */
    put_light(0x20000u, 4300.0f, -230.0f, -1170.0f, 100u, 0xc8c8c850u);
    CHECK(look(lit), "a flash is the same on finished surfaces and on new ones");
    n = differ(dark, lit);
    printf("flash: %d pixels\n", n);
    CHECK(n > 1000 && n < 20000, "and lights some of the floor");
    put_light(0x20000u, 4300.0f, -230.0f, -1170.0f, 96u, 0xc8c8c850u);
    CHECK(look(other) && differ(lit, other) == 0, "the radius goes in steps of 16");
    put_light(0x20000u, 4320.0f, -250.0f, -1170.0f, 100u, 0xc8c8c850u);
    CHECK(look(other) && differ(lit, other) > 100, "it moves, and leaves nothing behind");
    put_light(0x120000u, 4300.0f, -230.0f, -1170.0f, 100u, 0xc8c8c850u);
    CHECK(look(other) && differ(dark, other) == 0, "coloured lights are not for this renderer");
    put_light(0x20000u, 4300.0f, -230.0f, -1170.0f, 100u, 0xc8c8c800u);
    CHECK(look(other) && differ(dark, other) == 0, "faces take the low byte of the level");
    put_light(0x20000u, 4300.0f, -230.0f, -1170.0f, 100u, 0xc8c8c850u);
    CHECK(look(other) && differ(lit, other) == 0, "back again");
    put_light(0u, 4300.0f, -230.0f, -1170.0f, 100u, 0xc8c8c850u);
    CHECK(look(other) && differ(dark, other) == 0, "and dark again when it is gone");

    /* DIM_GLOW goes from 0 to 1 at 0.75 a second, and back; a frame counts for 0.1 s at most */
    for (i = 0; i <= 28; i++) {
        Scene_SetAnimTime((float)i * 0.1f);
        CHECK(look(lit), "glowing surfaces are kept up to date");
        if (i == 13) {                       /* the liquid moves too, so compare without a dimmer */
            CHECK(g_map->dimmers[0].intensity > 0.97f, "bright after 1.3 s");
            g_map->dimmers[0].name[0] = 'x';
            g_map->dimmers[0].intensity = 0.0f;
            CHECK(look(dark), "and so they are when it is out");
            g_map->dimmers[0].name[0] = 'D';
            n = differ(dark, lit);
            printf("glow: %d pixels\n", n);
            CHECK(n > 5000 && n < 40000, "the bridge glows");
        }
    }
    CHECK(!(g_map->dimmers[0].intensity > 0.0f), "dark after 2.8 s");

    /* The pictures' clock runs on while the game stands still, as behind the choice of an exit. */
    Scene_RunPictures(0.05f);
    (void)look(lit);
    for (i = 0; i < 5; i++) {
        Scene_RunPictures(0.1f);
        CHECK(look(other), "kept up to date");
    }
    CHECK(g_map->dimmers[0].intensity > 0.3f && differ(lit, other) > 1000, "the glow goes on");

    Scene_FlushMungeCache();
    Map_Free(g_map);
    Tex_Shutdown();
    printf("scene_light_realtest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
