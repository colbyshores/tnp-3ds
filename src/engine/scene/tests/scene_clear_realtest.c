/*
 * scene_clear_realtest.c - the see-through faces of two shipped maps.
 *
 * Provenance: original.
 *
 * Renders a place with its FF_TRANSLUCENT / FF_COLORZERO faces and again with them hidden
 * (FF_NODRAW). Where the pictures differ, the first must be the second seen through some texel
 * by way of TRANSTBL.LMP, or a texel of a face with holes; and the liquid must move with time.
 *
 *   scene_clear_realtest <MAPS.VPK> <TNP.VPK>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "map.h"
#include "pal.h"
#include "resource.h"
#include "tex.h"
#include "../render/world/world.h"
#include "../zone/zone.h"

#define W 320
#define H 200

static int failures, checks;
#define CHECK(cond, name) \
    do { checks++; if (!(cond)) { failures++; printf("FAIL: %s\n", name); } } while (0)

static int differ(const uint8_t *a, const uint8_t *b)
{
    int i, n = 0;
    for (i = 0; i < W * H; i++) n += a[i] != b[i];
    return n;
}

static void place(const char *name, float x, float y, float z, float yaw, uint32_t kind, int least)
{
    static uint8_t with[W * H], without[W * H], later[W * H];
    const uint8_t *trans = Tex_TransTBL();
    Map           *map = Map_Load(name);
    Scene_Camera   cam = { { x, y, z + 384.0f }, yaw, -65.0f, 0.0f, 0.0f };
    uint32_t       i;
    int            k, t, drawn, seen = 0, faces = 0;

    CHECK(map != NULL, "the map loads");
    if (map == NULL)
        return;
    for (i = 0; i < map->faceCount; i++)               /* one kind at a time: no stacks */
        if ((map->faces[i].flags & WORLD_EMIT_TRANS_MASK) != 0u &&
            (map->faces[i].flags & kind) == 0u)
            map->faces[i].flags |= WORLD_FF_NODRAW;
    Scene_SetAnimTime(1.0f);
    CHECK(Scene_RenderMapToIndex8Camera(map, W, H, with, &drawn, &cam) >= 0, "renders");
    Scene_SetAnimTime(1.3f);
    (void)Scene_RenderMapToIndex8Camera(map, W, H, later, &drawn, &cam);
    Scene_SetAnimTime(1.0f);
    for (i = 0; i < map->faceCount; i++)
        if ((map->faces[i].flags & kind) != 0u) {
            map->faces[i].flags |= WORLD_FF_NODRAW;
            faces++;
        }
    (void)Scene_RenderMapToIndex8Camera(map, W, H, without, &drawn, &cam);
    for (k = 0; k < W * H; k++) {
        if (with[k] == without[k])
            continue;
        for (t = 0; t < 256; t++)
            if (trans[t << 8 | without[k]] == with[k])
                break;
        seen += kind == WORLD_FF_COLORZERO || t < 256;
    }
    drawn = differ(with, without);
    printf("%s: %d faces, %d pixels, %d of them explained, %d move\n", name, faces, drawn, seen,
           differ(with, later));
    CHECK(drawn >= least, "they are on the picture");
    CHECK(seen >= drawn - drawn / 20, "through the translucency table");
    if (kind == WORLD_FF_TRANSLUCENT)
        CHECK(differ(with, later) > least / 4, "the liquid moves");
    Scene_FlushMungeCache();
    Map_Free(map);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: %s MAPS.VPK TNP.VPK\n", argv[0]);
        return 2;
    }
    PAL_Init();
    if (Resource_Init(argv[1]) != RESOURCE_OK || Resource_Mount(argv[2]) < 0 ||
        Zone_Create("main", 16u << 20) == NULL || Tex_Init() != TEX_OK) {
        printf("FAIL: no packs, zone or tables\n");
        return 1;
    }
    place("MAPS\\SEWER.VBM", -6280.0f, -4008.0f, 0.2f, 45.3f, WORLD_FF_TRANSLUCENT, 4000);
    place("MAPS\\CAMPUS.VBM", -160.0f, -1707.5f, -319.8f, 90.0f, WORLD_FF_COLORZERO, 500);
    Scene_FlushMungeCache();
    Tex_Shutdown();
    printf("scene_clear_realtest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
