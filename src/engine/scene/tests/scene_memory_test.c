/*
 * scene_memory_test.c - scene.c when textures do not load, and with more faces than usual.
 *
 * Provenance: original.
 *
 * Includes scene.c, with a texture loader and an allocator of its own, so nothing here needs a
 * pack. The rest of the engine comes from libengine.a.
 */
#include <stdio.h>

#include "tex/tex.h"
#include "pal.h"

static int fake_loads, fake_mode;           /* 0 loads, 1 no memory, 2 no such texture */
static int no_lists;
static Tex *fake_load(const char *name);
static tex_result fake_result(void) { return fake_mode == 1 ? TEX_ERR_MEMORY : TEX_ERR_RESOURCE; }
static void fake_free(Tex *t) { (void)t; }
static tex_result fake_mips(const Tex *t, TexMip out[TEX_MIP_LEVELS]);
static int fake_width(const Tex *t) { (void)t; return 8; }
static void *fake_realloc(void *p, size_t n) { return no_lists ? NULL : (PAL_Mem_Realloc)(p, n); }

#define Tex_Load       fake_load
#define Tex_LastResult fake_result
#define Tex_Free       fake_free
#define Tex_GetMips    fake_mips
#define Tex_Width      fake_width
#define Tex_Height     fake_width
#define PAL_Mem_Realloc(p, n) fake_realloc(p, n)
#include "../scene.c"

static uint8_t g_texels[128];
static char    g_handle;
static Tex *fake_load(const char *name)
{
    (void)name;
    fake_loads++;
    return fake_mode != 0 ? NULL : (Tex *)(void *)&g_handle;
}
static tex_result fake_mips(const Tex *t, TexMip out[TEX_MIP_LEVELS])
{
    int i, at = 0, size = 64;

    (void)t;
    for (i = 0; i < (int)TEX_MIP_LEVELS; i++, at += size, size /= 4) {
        out[i].pixels = g_texels + at;
        out[i].size = (size_t)size;
    }
    return TEX_OK;
}

static int failures, checks;
#define CHECK(cond, name) \
    do { checks++; if (!(cond)) { failures++; printf("FAIL: %s\n", name); } } while (0)

int main(void)
{
    static char       names[3 * MAP_TEXTURENAME_LEN];
    static MapFace    face[5000];
    static EntityPool pool;
    Map         map;
    Ren_Texture tex;
    SceneTex   *cache;
    WorldFace   w;
    int         i, n;

    PAL_Init();
    if (Zone_Create("main", 8u << 20) == NULL)
        return 1;
    memset(&map, 0, sizeof map);
    snprintf(names, sizeof names, "one");
    snprintf(names + MAP_TEXTURENAME_LEN, MAP_TEXTURENAME_LEN, "two");
    snprintf(names + 2 * MAP_TEXTURENAME_LEN, MAP_TEXTURENAME_LEN, "three");
    map.textureCount = 3;
    map.textureNames = names;
    map.faces = face;
    map.faceCount = 5000;
    EntityPool_Init(&pool);

    /* --- a texture for which there was no memory --- */
    cache = scene_tex_cache_ensure(&map);
    fake_mode = 1;
    CHECK(cache != NULL && !scene_mip(&map, &cache[0], 0, 0, &tex) && fake_loads == 1, "no memory");
    for (i = 0; i < 5; i++, g_frameNo++) (void)scene_mip(&map, &cache[0], 0, 0, &tex);
    CHECK(fake_loads == 1, "not asked for again in every frame");
    fake_mode = 0;
    g_frameNo += SCENE_RETRY_FRAMES;
    CHECK(scene_mip(&map, &cache[0], 0, 0, &tex) && fake_loads == 2, "but soon after");
    fake_mode = 2;
    for (i = 0; i < 100; i++, g_frameNo++) (void)scene_mip(&map, &cache[1], 1, 0, &tex);
    CHECK(fake_loads == 3, "one that does not exist is asked for once");

    /* --- loading ahead --- */
    Scene_FlushMungeCache();
    fake_mode = 0;
    fake_loads = 0;
    scene_munge_cache_ensure(&map, Tex_Colormap());
    scene_preload(&map, &pool);
    scene_preload(&map, &pool);
    CHECK(fake_loads == 3, "a level's textures are loaded ahead, once");
    Scene_FlushMungeCache();
    scene_munge_cache_ensure(&map, Tex_Colormap());
    scene_preload(&map, &pool);
    CHECK(fake_loads == 6, "and again after a flush");

    /* --- moving lights on a sprite --- */
    {
        const float at[3] = { 10.0f, 20.0f, 30.0f };
        Entity     *e = Entity_At(&pool, 3);

        CHECK(scene_sprite_light(40, at) == 40, "no light, no change");
        Entity_SetOrigin(e, 58.0f, 20.0f, 30.0f);                   /* 48 away */
        Entity_SetRaw(e, 0x11cu / 4u, 0x80020000u);
        Entity_SetRaw(e, 0x14cu / 4u, 100u);                        /* the renderer has 96 */
        Entity_SetRaw(e, 0x150u / 4u, 0x50u);
        scene_lights_collect(&pool);
        CHECK(g_lights == 1 && scene_sprite_light(40, at) == 80, "half its level at half way");
        Entity_SetRaw(e, 0x150u / 4u, 0xc8c8c850u);
        scene_lights_collect(&pool);
        CHECK(scene_sprite_light(40, at) == 255, "a coloured one: as bright as can be");
        Entity_SetOrigin(e, 14.0f, 20.0f, 30.0f);
        scene_lights_collect(&pool);
        CHECK(scene_sprite_light(40, at) < 0, "close by, retail's sum wraps");
        Entity_SetOrigin(e, 10.0f, 20.0f, 127.0f);
        scene_lights_collect(&pool);
        CHECK(scene_sprite_light(40, at) == 40, "out of reach");
        for (i = 0; i < 40; i++) {
            Entity_SetRaw(Entity_At(&pool, 100 + (int)i), 0x11cu / 4u, 0x80020000u);
            Entity_SetRaw(Entity_At(&pool, 100 + (int)i), 0x14cu / 4u, 64u);
            Entity_SetRaw(Entity_At(&pool, 100 + (int)i), 0x150u / 4u, 1u);
        }
        scene_lights_collect(&pool);
        CHECK(g_lights == 16, "sixteen at most");
        scene_lights_collect(NULL);
        CHECK(g_lights == 0, "none without actors");
    }

    /* --- more faces than retail has room for --- */
    cache = scene_tex_cache_ensure(&map);
    for (i = 0, n = 0; i < 5000; i++) {
        memset(&w, 0, sizeof w);
        face[i].textureId = 0;              /* its texels are all 0: holes */
        face[i].flags = i % 5 == 0 ? WORLD_FF_TRANSLUCENT : 0u;
        w.face = &face[i];
        w.brush = i % 5 != 1;
        w.translucent = i % 5 <= 1;
        n += scene_clear_note(&map, cache, &w);
    }
    CHECK(n == 5000 && g_clear.world.count == 1000 && g_clear.brush.count == 1000 &&
              g_clear.cut.count == 3000 && g_clear.cut.face[2999] == &face[4999],
          "5000 see-through faces are all kept");
    no_lists = 1;
    memset(&g_clear, 0, sizeof g_clear);
    CHECK(scene_clear_note(&map, cache, &w) == 0, "without memory a face is drawn at once instead");
    no_lists = 0;

    /* --- a warped liquid far from the origin, and garbage --- */
    CHECK(scene_warp_origin(100000.0f, 256) == (float)(100000 % 512) * 65536.0f &&
              scene_warp_origin(-100000.0f, 128) == -(float)(100000 % 256) * 65536.0f,
          "whole turns are taken off, per axis");
    CHECK(scene_warp_origin(NAN, 64) == 0.0f && scene_warp_origin(1e20f, 64) == 0.0f,
          "garbage is the origin");
    printf("scene_memory_test: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
