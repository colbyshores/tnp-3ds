/*
 * census.c - where the maps use which wall and floor texture, read by the engine's own map loader.
 *
 *   census TNP.VPK MAPS.VPK > usage.tsv
 *   map, texture, faces drawn, area in units of the world, the widest a single face goes across and down in repeats of
 *   the texture, flags of all faces together (map.h, MAP_FF_*; world.h, WORLD_FF_*), 1 = a liquid of the engine's list, faces
 *   on which the game sees through index 0: those with FF_COLORZERO or see-through, and all of brushes (0x498200)
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "map/map.h"
#include "render/world/world.h"
#include "resource/resource.h"
#include "tex/liquid.h"
#include "tex/tex.h"
#include "zone/zone.h"

typedef struct { int faces, holes; double area; float across, down; uint32_t flags; } Use;

static double area_of(const MapFace *f)
{
    double a[3] = { 0.0, 0.0, 0.0 };
    int    i;

    for (i = 1; i + 1 < (int)f->vertexCount; i++) {
        const MapVertex *o = f->vertices[0], *p = f->vertices[i], *q = f->vertices[i + 1];
        const double     u[3] = { p->x - o->x, p->y - o->y, p->z - o->z }, v[3] = { q->x - o->x, q->y - o->y, q->z - o->z };

        a[0] += u[1] * v[2] - u[2] * v[1];
        a[1] += u[2] * v[0] - u[0] * v[2];
        a[2] += u[0] * v[1] - u[1] * v[0];
    }
    return 0.5 * sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
}

static void one_map(const char *name)
{
    Map     *map = Map_Load(name);
    Use     *use;
    uint8_t *brush;
    uint32_t i;
    int      k;

    if (map == NULL || (use = calloc(map->textureCount + 1u, sizeof *use)) == NULL) {
        fprintf(stderr, "census: %s did not load\n", name);
        return;
    }
    brush = calloc(map->faceCount + 1u, 1);
    for (i = 0u; brush != NULL && i < map->polyobjCount; i++)
        for (k = 0; k < map->polyobjs[i].faceCount; k++)
            if ((uint32_t)(map->polyobjs[i].startFace + k) < map->faceCount)
                brush[map->polyobjs[i].startFace + k] = 1u;
    for (i = 0u; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        Use           *u;
        float          least[2] = { 1e9f, 1e9f }, most[2] = { -1e9f, -1e9f };
        char           path[128];
        Tex           *tex;
        int            j, size[2] = { 64, 64 };

        if (f->textureId >= map->textureCount || (f->flags & WORLD_EMIT_SKIP_MASK) != 0u)
            continue;
        u = &use[f->textureId];
        if (Map_TexturePath(map, f->textureId, path, sizeof path) == MAP_OK && (tex = Tex_Load(path)) != NULL) {
            size[0] = Tex_Width(tex);
            size[1] = Tex_Height(tex);
            Tex_Free(tex);
        }
        for (j = 0; j < (int)f->vertexCount; j++)
            for (k = 0; k < 2; k++) {
                const float *m = f->texSys->uv + 3 * k;
                const float  at = (f->vertices[j]->x * m[0] + f->vertices[j]->y * m[1] + f->vertices[j]->z * m[2]) / (float)size[k];

                least[k] = at < least[k] ? at : least[k];
                most[k] = at > most[k] ? at : most[k];
            }
        u->faces++;
        u->holes += (f->flags & (WORLD_EMIT_TRANS_MASK | WORLD_FF_COLORZERO)) != 0u || (brush != NULL && brush[i] != 0u);
        u->area += area_of(f);
        u->across = most[0] - least[0] > u->across ? most[0] - least[0] : u->across;
        u->down = most[1] - least[1] > u->down ? most[1] - least[1] : u->down;
        u->flags |= f->flags;
    }
    for (i = 0u; i < map->textureCount; i++)
        if (use[i].faces != 0)
            printf("%s\t%s\t%d\t%.0f\t%.2f\t%.2f\t%08x\t%d\t%d\n", name + 5, Map_TextureName(map, i), use[i].faces, use[i].area,
                   (double)use[i].across, (double)use[i].down, (unsigned)use[i].flags, Tex_LiquidFind(Map_TextureName(map, i)) >= 0,
                   use[i].holes);
    free(brush);
    free(use);
    Map_Free(map);
}

int main(int argc, char **argv)
{
    static const char *const maps[] = { "BAMC", "CAMPUS", "CATHEDRA", "COLOSSUS", "COMPANY", "DOME", "DOWNTOWN", "GENERATE",
                                        "ILABS", "KAW1", "KAW2", "KAW3", "MALL", "MCC", "MDEPOT", "MISSION", "NUCLEAR", "PRISON", "PROVING",
                                        "RIVER", "SEWER", "TRANSIT", "ZOO" };
    char   name[64];
    size_t i;

    if (argc != 3 || Resource_Init(argv[1]) != RESOURCE_OK || Resource_Mount(argv[2]) < 0 ||
        Zone_Create("main", 256u << 20) == NULL || Tex_Init() != TEX_OK) {
        fprintf(stderr, "usage: census TNP.VPK MAPS.VPK\n");
        return 2;
    }
    for (i = 0u; i < sizeof maps / sizeof maps[0]; i++) {
        snprintf(name, sizeof name, "MAPS\\%s.VBM", maps[i]);
        one_map(name);
    }
    return 0;
}
