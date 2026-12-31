/*
 * gpu_scene_selftest.c - what the GPU renderer hands to the chip, with a chip of our own that only writes it
 * down: every face's triangles once, in the right state; colours, lights, liquids, sprites; nothing left behind.
 *
 * Usage: gpu_scene_selftest TNP.VPK MAPS.VPK
 * With PAL_JOBS_PTHREAD there is a second processor, and the faces are done beside the rest.
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu/gpu_atlas.h"
#include "gpu/gpu_scene.h"
#include "gpu/gpu_walk.h"
#include "../pal/common/gpu.h"
#include "../pal/common/jobs.h"
#include "render/view/view.h"
#include "render/world/world.h"
#include "resource/resource.h"
#include "tex/liquid.h"
#include "tex/tex.h"
#include "zone/zone.h"
#ifdef PAL_JOBS_PTHREAD
#include <pthread.h>
#endif

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

/* ---- the heap, which can be made to have no room for one size ------------------- */

static size_t g_noRoomFor;

void *PAL_Mem_Alloc(size_t n) { return n != 0u && n == g_noRoomFor ? NULL : calloc(1, n != 0u ? n : 1u); }
void *PAL_Mem_Realloc(void *p, size_t n) { return realloc(p, n != 0u ? n : 1u); }
void  PAL_Mem_Free(void *p) { free(p); }

/* ---- the chip ------------------------------------------------------------------ */

typedef struct { int live, w, h, mips, loaded; unsigned flags; uint32_t pixels; uint8_t rgba[256][4]; } FakeTexture;
static FakeTexture    g_texture[PAL_GPU_TEXTURES];
static int            g_live, g_twice, g_open;
static pal_gpu_vertex g_lasting[65536], g_vertex[PAL_GPU_VERTICES];
static uint16_t       g_index[PAL_GPU_INDICES];
static int            g_lastings, g_shows;
static atomic_int     g_vertices, g_indices, g_verticesBack, g_indicesBack;
static pal_gpu_picture g_picture;                                /* the last one, and its corners */
static pal_gpu_draw    g_draw[4096];
static int             g_shownVertices, g_shownIndices;

int  PAL_Gpu_Open(void) { g_open = 1; return 1; }
void PAL_Gpu_Close(void) { g_open = 0; }
static int g_room = PAL_GPU_VERTICES;      /* for corners */
static int g_refuse, g_asked;              /* no more textures; how often one was wanted */
static int g_width = 640, g_height = 480, g_lightsMost = 16;
static float g_depth;                      /* the slider for depth */
int  PAL_Gpu_Info(pal_gpu_info *out)
{
    memset(out, 0, sizeof *out);
    out->width = g_width;
    out->height = g_height;
    out->lights = g_lightsMost;
    out->depth = g_depth;
    return g_open;
}

int PAL_Gpu_Texture(int w, int h, int mips, unsigned flags)
{
    int i;

    g_asked++;
    for (i = 1; i < PAL_GPU_TEXTURES && g_texture[i].live; i++) { }
    if (i == PAL_GPU_TEXTURES || g_refuse)
        return 0;
    memset(&g_texture[i], 0, sizeof g_texture[i]);
    g_texture[i].live = 1;
    g_texture[i].w = w;
    g_texture[i].h = h;
    g_texture[i].mips = mips;
    g_texture[i].flags = flags;
    g_live++;
    return i;
}

void PAL_Gpu_TextureLoad(int t, int mip, const uint8_t *px, const uint8_t rgba[256][4])
{
    const int n = (g_texture[t].w >> mip) * (g_texture[t].h >> mip);
    int       i;

    CHECK(g_texture[t].live && mip < g_texture[t].mips);
    g_texture[t].loaded |= 1 << mip;
    memcpy(g_texture[t].rgba, rgba, sizeof g_texture[t].rgba);
    for (i = 0; mip == 0 && i < n; i++)
        g_texture[t].pixels = g_texture[t].pixels * 31u + px[i];
}

int  PAL_Gpu_TextureEtc1(int w, int h, int mips, unsigned flags, int alpha, uint8_t *data, const uint8_t *tone)
{
    (void)alpha; (void)data; (void)tone;
    return PAL_Gpu_Texture(w, h, mips, flags);
}

void PAL_Gpu_TextureFree(int t)
{
    g_twice += !g_texture[t].live;
    g_live -= g_texture[t].live;
    g_texture[t].live = 0;
}

int PAL_Gpu_LightTexture(int w, int h, const uint8_t *grey)
{
    (void) grey;
    return PAL_Gpu_Texture(w, h, 1, 3u);
}

int PAL_Gpu_Lasting(const pal_gpu_vertex *v, int n)
{
    memcpy(g_lasting, v, (size_t) n * sizeof *v);
    g_lastings = n;
    return 1;
}

pal_gpu_vertex *PAL_Gpu_Vertices(int n, int *first)
{
    const int at = atomic_fetch_add(&g_vertices, n);

    if (at + n + g_verticesBack > g_room) {
        atomic_fetch_sub(&g_vertices, n);
        return NULL;
    }
    return g_vertex + (*first = at);
}

uint16_t *PAL_Gpu_Indices(int n, int *first)
{
    const int at = atomic_fetch_add(&g_indices, n);

    if (at + n + g_indicesBack > PAL_GPU_INDICES) {
        atomic_fetch_sub(&g_indices, n);
        return NULL;
    }
    return g_index + (*first = at);
}

pal_gpu_vertex *PAL_Gpu_VerticesBack(int n, int *first)
{
    const int at = atomic_fetch_add(&g_verticesBack, n);

    if (at + n + g_vertices > g_room) {
        atomic_fetch_sub(&g_verticesBack, n);
        return NULL;
    }
    return g_vertex + (*first = g_room - at - n);
}

uint16_t *PAL_Gpu_IndicesBack(int n, int *first)
{
    const int at = atomic_fetch_add(&g_indicesBack, n);

    if (at + n + g_indices > PAL_GPU_INDICES) {
        atomic_fetch_sub(&g_indicesBack, n);
        return NULL;
    }
    return g_index + (*first = PAL_GPU_INDICES - at - n);
}

/* Was it given out for this picture? */
static int given(int at, int n, int front, int back, int most)
{
    return at >= 0 && n > 0 && (at + n <= front || (at >= most - back && at + n <= most));
}

void PAL_Gpu_Show(const pal_gpu_picture *p)
{
    int i, k;

    g_picture = *p;
    memcpy(g_draw, p->draw, (size_t) p->draws * sizeof *p->draw);
    for (i = 0; i < p->draws; i++) {
        const pal_gpu_draw *d = &g_draw[i];

        CHECK(d->count > 0 && d->count % 3 == 0 && given(d->first, d->count, g_indices, g_indicesBack, PAL_GPU_INDICES));
        CHECK(d->texture == 0 || g_texture[d->texture].live);
        CHECK(d->light == 0 || g_texture[d->light].live);
        for (k = 0; k < d->count; k++)
            if (d->lasting ? g_index[d->first + k] >= g_lastings
                           : !given(g_index[d->first + k], 1, g_vertices, g_verticesBack, g_room))
                break;
        CHECK(k == d->count);
    }
    g_shownVertices = g_vertices + g_verticesBack;
    g_shownIndices = g_indices + g_indicesBack;
    g_vertices = g_indices = g_verticesBack = g_indicesBack = 0;
    g_shows++;
}

void PAL_Gpu_Wait(void) { }
int PAL_Gpu_ReadPixels(uint8_t *rgb, int w, int h) { (void) rgb; (void) w; (void) h; return 0; }
int pal_gpu_show_plain(const uint8_t *px, int w, int h, int stride, const uint8_t *pal)
{
    (void) px; (void) w; (void) h; (void) stride; (void) pal;
    return 0;
}

/* ---- help ---------------------------------------------------------------------- */

typedef struct { uint32_t key; int what, lights; } Triangle;     /* what: texture number, or the chip's */

static uint32_t point(float x, float y, float z)
{
    const float v[3] = { x, y, z };
    uint32_t    b[3];

    memcpy(b, v, sizeof b);
    return (b[0] * 0x9E3779B1u ^ b[1] * 0x85EBCA77u ^ b[2] * 0xC2B2AE3Du) * 0x27D4EB2Fu;
}

static int by_key(const void *a, const void *b)
{
    const Triangle *p = a, *q = b;

    return p->key != q->key ? (p->key < q->key ? -1 : 1) : p->lights - q->lights;
}

static const Ren_View *look_from(float x, float y, float z)
{
    static Ren_View v;

    memset(&v, 0, sizeof v);
    v.origin = Ren_V3(x, y, z);
    v.forward = Ren_V3(1.0f, 0.0f, 0.0f);
    v.right = Ren_V3(0.0f, -1.0f, 0.0f);
    v.up = Ren_V3(0.0f, 0.0f, 1.0f);
    v.width = 320;
    v.height = 200;
    v.centreX = 160.0f;
    v.centreY = 100.0f;
    v.vpFov = 1.5f;
    v.aspect = 5.0f / 6.0f;
    return &v;
}

/* On 4:3 nothing changes, planes and all; on 5:3 the height stays, the width grows by a quarter, and the
 * side planes go along: a point just inside the wider picture is not outside of them. */
static void test_fit(void)
{
    Ren_Camera cam = { { 100.0f, 200.0f, 300.0f }, 0.7f, -0.3f, 0.0f };
    Ren_View   a, b;
    int        i, k;

    View_Setup(&a, 320, 200);
    View_SetCamera(&a, &cam, 58.72f * 3.14159265f / 180.0f);
    b = a;
    Gpu_FitView(&b);
    CHECK(fabsf(b.vpFov - a.vpFov) < 1e-5f && fabsf(b.aspect - a.aspect) < 1e-5f);
    for (i = 0; i < VIEW_PLANES; i++)
        for (k = 0; k < 4; k++)
            CHECK(fabsf(b.frustum[i][k] - a.frustum[i][k]) < 0.001f);
    g_width = 400;
    g_height = 240;
    Gpu_FitView(&b);
    g_width = 640;
    g_height = 480;
    CHECK(fabsf(b.vpFov / a.vpFov - 1.25f) < 1e-4f && fabsf(b.vpFov / b.aspect - a.vpFov / a.aspect) < 1e-4f);
    for (i = -1; i <= 1; i += 2) {
        const Ren_Vec3 in = Ren_V3Add(b.origin, Ren_V3Add(Ren_V3Scale(b.forward, 1000.0f),
                                                          Ren_V3Scale(b.right, 499.0f * b.vpFov * (float) i)));
        const Ren_Vec3 out = Ren_V3Add(b.origin, Ren_V3Add(Ren_V3Scale(b.forward, 1000.0f),
                                                           Ren_V3Scale(b.right, 501.0f * b.vpFov * (float) i)));

        CHECK(View_PointInside(&b, &in) && !View_PointInside(&b, &out) && !View_PointInside(&a, &in));
    }
}

static const pal_gpu_vertex *corner_of(const pal_gpu_draw *d, int k)
{
    return (d->lasting ? g_lasting : g_vertex) + g_index[d->first + k];
}

/* Every face of the map in one picture: each triangle must come out once, with the lights that reach its face,
 * and one texture of the chip for each of the map's. */
static void test_world(const Map *map, const GpuLight *light, int lights)
{
    WorldFace *list = calloc(map->faceCount, sizeof *list);
    Triangle  *want = malloc(200000 * sizeof *want), *got = malloc(200000 * sizeof *got);
    int       *handle = calloc(map->textureCount + 1u, sizeof *handle);
    int        n = 0, wants = 0, gots = 0, brushes = 0, wrong = 0, mixed = 0, i, k;
    uint32_t   f;

    for (f = 0; f < map->faceCount; f++) {
        uint32_t p;

        list[n].face = &map->faces[f];
        for (p = 0; p < map->polyobjCount; p++)
            list[n].brush |= (int) f >= map->polyobjs[p].startFace &&
                             (int) f < map->polyobjs[p].startFace + map->polyobjs[p].faceCount;
        brushes += list[n++].brush;
    }
    CHECK(brushes > 500);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), light, lights, 0.0f);
    Gpu_World(list, n);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    for (i = 0; i < n; i++) {
        const MapFace *m = list[i].face;
        uint8_t        tri[253][3];
        int            mask = 0;

        for (k = 0; k < lights && !list[i].brush; k++)
            mask |= GpuLight_Reaches(&light[k], m->mins, m->maxs) << k;
        GpuLight_Triangles(m, tri);
        for (k = 0; k < (int) m->vertexCount - 2; k++, wants++) {
            const MapVertex *a = m->vertices[tri[k][0]], *b = m->vertices[tri[k][1]], *c = m->vertices[tri[k][2]];

            want[wants].key = point(a->x, a->y, a->z) + point(b->x, b->y, b->z) + point(c->x, c->y, c->z);
            want[wants].what = m->textureId;
            want[wants].lights = mask;
        }
    }
    for (i = 0; i < g_picture.draws; i++) {
        const pal_gpu_draw *d = &g_draw[i];

        for (k = 0; k < d->count; k += 3, gots++) {
            const pal_gpu_vertex *a = corner_of(d, k), *b = corner_of(d, k + 1), *c = corner_of(d, k + 2);

            got[gots].key = point(a->x, a->y, a->z) + point(b->x, b->y, b->z) + point(c->x, c->y, c->z);
            got[gots].what = d->texture;
            got[gots].lights = d->lights;
        }
    }
    CHECK(gots == wants);
    CHECK(Gpu_Stats()->triangles == wants && Gpu_Stats()->faces == n);
    qsort(want, (size_t) wants, sizeof *want, by_key);
    qsort(got, (size_t) gots, sizeof *got, by_key);
    for (i = 0; i < wants && i < gots; i++) {
        wrong += want[i].key != got[i].key || want[i].lights != got[i].lights;
        /* a place that two faces share says nothing about which is which */
        if ((i > 0 && want[i - 1].key == want[i].key) || (i + 1 < wants && want[i + 1].key == want[i].key))
            continue;
        if (handle[want[i].what] == 0)
            handle[want[i].what] = got[i].what;
        mixed += handle[want[i].what] != got[i].what;
    }
    CHECK(wrong == 0);
    CHECK(mixed == 0);
    printf("%d faces, %d triangles in %d draws, %d corners that last, %d of the picture\n", n, gots,
           g_picture.draws, g_lastings, g_shownVertices);
    CHECK(g_picture.draws < 900);
    free(list);
    free(want);
    free(got);
    free(handle);
}

/* Is there a corner at this place with this light? */
static int has_corner(float x, float y, float z, int r, int g, int b)
{
    int i, n = 0;

    for (i = 0; i < g_lastings; i++)
        n += g_lasting[i].x == x && g_lasting[i].y == y && g_lasting[i].z == z && g_lasting[i].rgba[0] == r &&
             g_lasting[i].rgba[1] == g && g_lasting[i].rgba[2] == b;
    return n;
}

static const MapFace *g_late[4000];
static int            g_lates;
static int keep_late(const MapFace *f, void *ctx) { (void) ctx; if (g_lates < 4000) g_late[g_lates++] = f; return 1; }

/* Against the software renderer's walk from many places: whatever that finds is drawn, the see-through ones in
 * the same order; and not much more than that. */
static void test_walk(const Map *map)
{
    WorldFace *list = malloc(map->faceCount * sizeof *list);
    uint8_t   *there = malloc(map->faceCount);
    GpuSeen   *seen = malloc(map->faceCount * sizeof *seen);
    long       found = 0, all = 0;
    int        shot, lost = 0, twice = 0, order = 0, unlit = 0, i, k, n, m, stop;
    GpuLight   lamp;
    GpuTree    tree = { 0 };

    CHECK(GpuWalk_Build(&tree, map));
    srand(7);
    for (shot = 0; shot < 60; shot++) {
        const MapFace *near = &map->faces[(uint32_t) rand() % map->faceCount];
        Ren_Camera     cam = { { near->mins[0] + 40.0f, near->mins[1] + 40.0f, near->maxs[2] + (float) (rand() % 600) },
                               (float) (rand() % 628) * 0.01f, (float) (rand() % 300 - 150) * 0.01f, 0.0f };
        Ren_View       v;

        View_Setup(&v, 320, 200);
        View_SetCamera(&v, &cam, 58.72f * 3.14159265f / 180.0f);
        n = World_CollectFaces(&v, &v.origin, map, list, (int) map->faceCount, (int) map->faceCount, &stop);
        memset(&lamp, 0, sizeof lamp);
        GpuLight_Set(&lamp, near->mins, 300.0f, 0x64u, 0u);
        m = GpuWalk_Faces(map, &tree, &v, &lamp, 1, seen, (int) map->faceCount);
        memset(there, 0, map->faceCount);
        for (i = 0; i < m; i++) {
            twice += there[seen[i].face]++ != 0u;
            unlit += seen[i].lights != (unsigned) GpuLight_Reaches(&lamp, map->faces[seen[i].face].mins,
                                                                 map->faces[seen[i].face].maxs);
        }
        for (i = 0; i < n; i++)
            lost += there[list[i].face - map->faces] == 0u;
        found += n;
        all += m;
        g_lates = 0;
        Gpu_Begin(map, 1u, &v, NULL, 0, 0.0f);
        Gpu_Static(keep_late, NULL, NULL, 0);
        Gpu_Join();
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        for (i = k = 0; i < n; i++)
            if (list[i].translucent) {
                while (k < g_lates && g_late[k] != list[i].face)
                    k++;
                order += k == g_lates;
            }
    }
    printf("60 places: %ld faces by the software's walk, %ld by the chip's\n", found, all);
    CHECK(lost == 0 && twice == 0 && order == 0 && unlit == 0);
    CHECK(found > 5000 && all < found * 3);
    free(list);
    free(there);
    GpuWalk_Free(&tree);
    free(seen);
}

/* What the ray must find: every face held against it, without the tree. */
static float ray_by_hand(const Map *map, const GpuTree *tree, const float from[3], const float along[3], float far)
{
    float best = far;
    int   i, side, j, k;

    for (i = 0; i < tree->count; i++)
        for (side = 0; side < 2 && tree->node[i].plane != 0u; side++) {
            const GpuNode *n = &tree->node[i];
            const float    a = n->normal[0] * from[0] + n->normal[1] * from[1] + n->normal[2] * from[2] - n->dist;
            const float    b = n->normal[0] * along[0] + n->normal[1] * along[1] + n->normal[2] * along[2];
            const float    t = b != 0.0f ? -a / b : -1.0f;

            if ((a < 0.0f) != side || !(t >= 0.0f && t < best))
                continue;
            for (j = 0; j < n->count[side]; j++) {
                const MapFace *f = &map->faces[n->first[side] + j];

                for (k = 0; k < 3 && from[k] + along[k] * t >= f->mins[k] - 1.0f && from[k] + along[k] * t <= f->maxs[k] + 1.0f; k++) { }
                if (k == 3 && (f->flags & WORLD_EMIT_SKIP_MASK) == 0u && f->textureId != WORLD_NO_TEXTURE)
                    best = t;
            }
        }
    return best;
}

/* What either eye sees has to be inside of the view, near the camera, too: points just inside the edge of each eye's
 * picture, which is the edge of the chip's: across / depth = 1, as in pal_gpu_n3ds.c, begin_eye. */
static void test_depth_fit(const Map *map)
{
    static const float at[] = { 21.0f, 40.0f, 100.0f, 250.0f, 600.0f, 3000.0f };
    Ren_Camera cam = { { 100.0f, 200.0f, 300.0f }, 0.7f, -0.3f, 0.0f };
    Ren_View   v;
    int        deep, i, eye, edge, out = 0;

    g_width = 400;
    g_height = 240;
    g_depth = 1.0f;
    for (deep = 0; deep < 2; deep++) {
        Gpu_SetDepth(deep, 1.0f);
        Gpu_Forget();
        Gpu_SetFocus(700.0f);
        View_Setup(&v, 320, 200);
        View_SetCamera(&v, &cam, 58.72f * 3.14159265f / 180.0f);
        Gpu_FitView(&v);
        Gpu_Begin(map, 1u, &v, NULL, 0, 0.0f);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        CHECK(g_picture.apart > 0.0f);
        for (eye = -1; eye <= 1; eye += 2)
            for (edge = -1; edge <= 1; edge += 2)
                for (i = 0; i < 6; i++) {
                    const float    aside = (float) eye * g_picture.apart, turn = aside / g_picture.focus;
                    const float    x = 0.999f * (float) edge * at[i] / g_picture.scale[0] - turn * at[i] + aside;
                    const Ren_Vec3 p = Ren_V3Add(v.origin, Ren_V3Add(Ren_V3Scale(v.forward, at[i]), Ren_V3Scale(v.right, x)));

                    out += !View_PointInside(&v, &p);
                }
    }
    CHECK(out == 0);
    g_width = 640;
    g_height = 480;
    g_depth = 0.0f;
    Gpu_SetFocus(500.0f);
}

/* Depth for a screen that shows it: none without the slider; the glass stands by whom the camera follows, but not
 * where a tenth of the picture would come out of it by more than a twentieth of the width. */
static void test_depth(const Map *map)
{
    GpuTree tree = { 0 };
    int     shot, i, k, same = 0, nearer = 0, met = 0, held = 0, wrong = 0, order = 0;

    CHECK(GpuWalk_Build(&tree, map));
    Gpu_SetFocus(500.0f);
    srand(11);
    for (shot = 0; shot < 40; shot++) {
        const MapFace *by = &map->faces[(uint32_t) rand() % map->faceCount];
        Ren_Camera     cam = { { by->mins[0] + 40.0f, by->mins[1] + 40.0f, by->maxs[2] + (float) (rand() % 600) },
                               (float) (rand() % 628) * 0.01f, -1.2f, 0.0f };
        const float    from[3] = { cam.origin.x, cam.origin.y, cam.origin.z };
        Ren_View       v;
        float          hand[40], focus[2], slope[2];

        View_Setup(&v, 320, 200);
        View_SetCamera(&v, &cam, 58.72f * 3.14159265f / 180.0f);
        for (i = 0; i < 40; i++) {
            const float    a = (((float) (i % 8) + 0.5f) / 4.0f - 1.0f) * 0.5f * v.vpFov;
            const float    b = (((float) (i / 8) + 0.5f) / 2.5f - 1.0f) * 0.5f * v.vpFov / (v.aspect * 1.6f);
            const Ren_Vec3 to = Ren_V3Add(v.forward, Ren_V3Add(Ren_V3Scale(v.right, a), Ren_V3Scale(v.up, b)));
            const float    along[3] = { to.x, to.y, to.z }, t = GpuWalk_Ray(map, &tree, from, along, 2000.0f);

            hand[i] = ray_by_hand(map, &tree, from, along, 2000.0f);
            same += fabsf(t - hand[i]) < 0.5f;
            nearer += t < hand[i] - 0.5f;
            met += t < 2000.0f;
        }
        for (k = 0; k < 2; k++) {
            float nth = 0.0f;

            g_depth = 1.0f;
            Gpu_SetDepth(k, 1.0f);
            Gpu_Forget();                 /* the first picture of a map has the glass in its place at once */
            Gpu_Begin(map, 1u, &v, NULL, 0, 0.0f);
            Gpu_End();
            Gpu_Show(NULL, 0, 0);
            focus[k] = g_picture.focus;
            slope[k] = g_picture.apart / g_picture.focus;
            wrong += !(focus[k] >= 40.0f && focus[k] <= (k ? 1.25f : 0.7f) * 500.0f + 0.1f);
            for (i = 0; i < 40; i++)      /* the fifth nearest */
                if (hand[i] > nth) {
                    int less = 0, j;

                    for (j = 0; j < 40; j++)
                        less += hand[j] < hand[i];
                    nth = less <= 4 ? hand[i] : nth;
                }
            held += focus[k] < (k ? 1.25f : 0.7f) * 500.0f - 0.1f;
            order += focus[k] > 40.0f && focus[k] > nth * (k ? 2.5626f : 2.0f) + 1.0f;
        }
        wrong += fabsf(slope[0] / slope[1] - 0.05f / 0.032f) > 0.001f;
    }
    printf("40 places: of 1600 rays %d met a face, %d as by hand, %d too near; the glass was held back %d of 80 times, %d too far\n",
           met, same, nearer, held, order);
    CHECK(met > 800 && same >= 1560 && nearer == 0 && wrong == 0 && held > 5 && held < 75 && order <= 4);
    g_depth = 0.0f;
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.apart == 0.0f && g_picture.wide == 0);
    Gpu_SetWide(1);                        /* also of a picture without a world, as the title's */
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.wide == 1);
    Gpu_SetWide(0);
    Gpu_SetDepth(1, 0.0f);
    g_depth = 1.0f;
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.apart == 0.0f);
    g_depth = 0.0f;
    Gpu_SetDepth(1, 1.0f);
    GpuWalk_Free(&tree);
}

/* How much a picture can want at the most: from many places on a map, high and low, with all its brushes moved,
 * and eight lights around the eye. The limits have to be well above that. */
static int g_most[3];                     /* draws, triangles, corners of a picture's own */
static void test_room(const char *name)
{
    GpuTree    tree = { 0 };
    Map       *map = Map_Load(name);
    WorldFace *brush = calloc(map->faceCount, sizeof *brush);
    int        most[3] = { 0, 0, 0 }, n = 0, i, k, shot;

    for (i = 0; i < (int) map->polyobjCount; i++)
        for (k = 0; k < map->polyobjs[i].faceCount; k++, n++) {
            brush[n].face = &map->faces[map->polyobjs[i].startFace + k];
            brush[n].brush = 1;
        }
    CHECK(GpuWalk_Build(&tree, map));
    srand(3);
    for (shot = 0; shot < 80; shot++) {
        const MapFace *near = &map->faces[(uint32_t) rand() % map->faceCount];
        Ren_Camera     cam = { { near->mins[0] + 40.0f, near->mins[1] + 40.0f, near->maxs[2] + (float) (rand() % 1200) },
                               (float) (rand() % 628) * 0.01f, (float) -(rand() % 157) * 0.01f, 0.0f };
        GpuLight       light[8];
        WorldFace     *in = malloc((size_t) (n + 1) * sizeof *in);
        Ren_View       v;
        int            m = 0;

        View_Setup(&v, 320, 200);
        View_SetCamera(&v, &cam, 58.72f * 3.14159265f / 180.0f);
        for (i = 0; i < 8; i++) {
            const float at[3] = { cam.origin.x + (float) (rand() % 600 - 300), cam.origin.y + (float) (rand() % 600 - 300),
                                  near->maxs[2] };

            GpuLight_Set(&light[i], at, 200.0f, 0x64u, 128u);
        }
        if (shot == 40)
            for (i = 0; i < (int) map->vertexCount; i++)
                map->vertices[i].z += 0.5f;           /* now no brush stands where it stood */
        Gpu_Begin(map, 1u, &v, light, 8, 0.0f);
        (void) GpuWalk_Faces(map, &tree, &v, light, 8, NULL, 0);      /* for GpuWalk_Visible */
        for (i = 0; i < n; i++)
            if (GpuWalk_Visible(brush[i].face->mins, brush[i].face->maxs))
                in[m++] = brush[i];
        g_lates = 0;
        Gpu_Static(keep_late, NULL, in, m);
        Gpu_Join();
        for (i = 0; i < g_lates; i++)
            Gpu_Face(g_late[i], 0, 150);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        k = g_picture.draws;             most[0] = k > most[0] ? k : most[0];
        k = Gpu_Stats()->triangles;      most[1] = k > most[1] ? k : most[1];
        k = g_shownVertices;             most[2] = k > most[2] ? k : most[2];
        free(in);
    }
    printf("%-20s at most %4d draws, %5d triangles, %5d corners of a picture's own\n", name, most[0], most[1], most[2]);
    for (i = 0; i < 3; i++)
        g_most[i] = most[i] > g_most[i] ? most[i] : g_most[i];
    free(brush);
    GpuWalk_Free(&tree);
    Gpu_Forget();
    Map_Free(map);
}

/* Brushes go with the walls while they stand where they stood. */
static void test_still(const Map *map)
{
    WorldFace *list = calloc(map->faceCount, sizeof *list);
    int        n = 0, i, k, first = 0, still, moved = 0, walls, lasting = 0;

    for (i = 0; i < (int) map->polyobjCount; i++)
        for (k = 0; k < map->polyobjs[i].faceCount; k++, n++) {
            list[n].face = &map->faces[map->polyobjs[i].startFace + k];
            list[n].brush = 1;
            first += i == 0;
        }
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);       /* without planes: all walls */
    Gpu_Static(keep_late, NULL, NULL, 0);
    Gpu_Join();
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    walls = Gpu_Stats()->faces;
    for (i = 0; i < g_picture.draws; i++)
        lasting += g_draw[i].lasting ? g_draw[i].count : 0;
    for (k = 0; k < 3; k++) {             /* as it was, with one moved, back again */
        list[0].face->vertices[1]->z += k == 1 ? 1.0f : k == 2 ? -1.0f : 0.0f;
        Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        Gpu_Static(keep_late, NULL, list, n);
        Gpu_Join();
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        for (i = 0, still = -lasting; i < g_picture.draws; i++)
            still += g_draw[i].lasting ? g_draw[i].count : 0;
        moved = k == 1 ? moved - still : still;
        CHECK(Gpu_Stats()->faces == walls + n);
        CHECK(k == 1 ? moved >= first * 3 && moved < 2000 && g_shownVertices >= first * 3 : moved > 10000);
    }
    free(list);
}

static int faces_shown(const Map *map)
{
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    g_lates = 0;
    Gpu_Static(keep_late, NULL, NULL, 0);
    Gpu_Join();
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    return Gpu_Stats()->faces;
}

/* A saved level brings flags of its own: they count from Gpu_FacesChanged on. */
static void test_changed(Map *map)
{
    uint32_t  *was = malloc(map->faceCount * sizeof *was), i;
    const int  all = faces_shown(map);
    int        k;

    for (i = 0; i < map->faceCount; i++) {
        was[i] = map->faces[i].flags;
        map->faces[i].flags |= i % 2u ? WORLD_FF_NODRAW : 0u;
    }
    Gpu_FacesChanged();
    k = faces_shown(map);
    CHECK(all > 2000 && k > all / 3 && k < all * 2 / 3);
    for (i = 0; i < map->faceCount; i++)
        map->faces[i].flags = was[i];
    Gpu_FacesChanged();
    CHECK(faces_shown(map) == all);
    free(was);
}

/* A chip that has no more room for corners: what is drawn is drawn once, and a state that has no face is no state (one
 * each time a face found no room ran over the end of their list). Every brush is moved, so each of its faces wants corners. */
static void test_full(const Map *map)
{
    WorldFace *list = calloc(map->faceCount, sizeof *list);
    int        n = 0, i, k, room;

    for (i = 0; i < (int) map->polyobjCount; i++)
        for (k = 0; k < map->polyobjs[i].faceCount; k++, n++) {
            list[n].face = &map->faces[map->polyobjs[i].startFace + k];
            list[n].brush = 1;
        }
    CHECK(n > 1500);
    for (room = 0; room <= 400; room += 200) {
        int same = 0, indices = 0;

        g_room = room;
        Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        Gpu_World(list, n);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        for (i = 0; i < g_picture.draws; i++) {
            indices += g_draw[i].count;
            for (k = 0; k < i; k++)
                same += g_draw[k].texture == g_draw[i].texture && g_draw[k].light == g_draw[i].light;
        }
        CHECK(same == 0 && indices == Gpu_Stats()->triangles * 3 && g_shownVertices <= room);
        CHECK((g_picture.draws > 0) == (room > 0) && Gpu_Stats()->groups == g_picture.draws);
    }
    g_room = PAL_GPU_VERTICES;
    free(list);
}

/* Shown without a new picture: nothing of the last one, whose textures may be gone (the fake chip looks at each). */
static void test_stale(const Map *map)
{
    WorldFace one;
    int       k;

    memset(&one, 0, sizeof one);
    one.face = &map->faces[0];
    for (k = 0; k < 2; k++) {
        Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        Gpu_World(&one, 1);
        Gpu_End();
        if (k == 0) {
            Gpu_Show(NULL, 0, 0);
            CHECK(g_picture.draws == 1);
        } else {
            Gpu_Forget();                         /* the level ends before it is shown */
        }
        Gpu_Show(NULL, 0, 0);
        CHECK(g_picture.draws == 0);
    }
    one.face = NULL;                              /* and a brush face that is none is left out */
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_Static(keep_late, NULL, &one, 1);
    Gpu_Join();
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
}

/* No room for a page of light, here or on the chip: all faces have the light of their corners, as without a page. */
static void test_no_page(const Map *map)
{
    static pal_gpu_vertex want[65536];
    int                   k, i, n, pages = 0, same;

    Gpu_SetLook(GPU_LOOK_ORIGINAL);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    n = g_lastings;
    memcpy(want, g_lasting, (size_t) n * sizeof *want);
    Gpu_SetLook(GPU_LOOK_COMBINED);
    for (k = 0; k < 2; k++) {
        g_noRoomFor = k == 0 ? (size_t) GPU_PAGE * GPU_PAGE : 0u;
        Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        g_noRoomFor = 0u;
        Gpu_End();
        for (i = same = 0; i < n; i++)
            same += memcmp(&want[i], &g_lasting[i], sizeof *want) == 0;
        pages = n == g_lastings && same == n;
        CHECK(pages == (k == 0));                 /* the second time there is room: other light */
        Gpu_Forget();
    }
}

static void test_glow(void)               /* COMPANY has faces with the dimmer DIM_GLOW */
{
    Map           *map = NULL;
    const MapFace *f = NULL;
    WorldFace      one;
    float          before;
    uint32_t       i;

    CHECK((map = Map_Load("MAPS\\COMPANY.VBM")) != NULL);
    if (map == NULL)
        return;
    for (i = 0; i < map->faceCount && f == NULL; i++)
        if (map->faces[i].dimCount > 0u && map->faces[i].dimColors != NULL && map->faces[i].dims[0].dimmer != NULL &&
            map->faces[i].dimColors[0] > 40)
            f = &map->faces[i];
    CHECK(f != NULL);
    memset(&one, 0, sizeof one);
    one.face = f;
    f->dims[0].dimmer->intensity = 0.0f;
    Gpu_Begin(map, 2u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_World(&one, 1);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.draws == 1 && !g_draw[0].lasting && g_shownVertices == (int) f->vertexCount);
    before = (float) g_vertex[0].rgba[0];
    f->dims[0].dimmer->intensity = 0.5f;
    Gpu_Begin(map, 2u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_World(&one, 1);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(fabsf((float) g_vertex[0].rgba[0] - (before + 0.5f * (float) f->dimColors[0])) <= 1.0f);
    Gpu_Forget();
    Map_Free(map);
}

/* A sequence (elec0%d and its like): the picture changes at the halves of the clock, round(speed * t) mod count, unlike
 * the software's, which changes at the whole ones. */
static void test_sequence(void)
{
    float shift[2];
    int   entry, seen = 0, frame, sequence;

    for (entry = 0; entry < 64; entry++) {
        LiquidImage soft;
        int         t, n = 0, count = 0, last = 0, first = -1, other = 0;

        if (!Tex_LiquidChip(entry, 0.0f, &frame, shift, &sequence) || !sequence)
            continue;
        CHECK(frame == 0);
        for (t = 0; t < 4000; t++) {              /* in milliseconds */
            (void) Tex_LiquidChip(entry, (float) t * 0.001f, &frame, shift, &sequence);
            if (frame != last) {
                CHECK(frame == last + 1 || frame == 0);
                if (frame == 0 && count == 0)
                    count = last + 1;
                if (n++ == 0)
                    first = t;
                else if (n == 2)
                    other = t - first;            /* one picture's time; the first has half of it */
            }
            last = frame;
        }
        CHECK(n > 2 && count > 1 && first * 2 >= other - 4 && first * 2 <= other + 4);
        CHECK(Tex_LiquidImage(entry, 0.0f, &soft) == 0 || soft.sequence);
        seen++;
    }
    CHECK(seen > 0);
}

/* SEWER's sludge: speed, scroll and pictures by the clock (note, 3), no origin, twice the size. */
static void test_liquid(void)
{
    Map           *map = Map_Load("MAPS\\SEWER.VBM");
    const MapFace *f = NULL;
    WorldFace      one;
    float          shift[2], place[3][2], width;
    int            frame[2], sequence, entry = -1, i, k;

    CHECK(map != NULL);
    for (i = 0; map != NULL && f == NULL && i < (int) map->faceCount; i++) {
        entry = Tex_LiquidFind(map->textureNames + (size_t) map->faces[i].textureId * MAP_TEXTURENAME_LEN);
        if (entry >= 0 && Tex_LiquidChip(entry, 0.0f, &frame[0], shift, &sequence) && !sequence)
            f = &map->faces[i];
    }
    CHECK(f != NULL);
    if (f == NULL)
        return;
    memset(&one, 0, sizeof one);
    one.face = f;
    for (k = 0; k < 2; k++) {
        Gpu_Begin(map, 4u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, k ? 0.7f : 0.0f);
        one.brush = (uint8_t) k;                  /* on a brush all the same */
        Gpu_World(&one, 1);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        CHECK(g_picture.draws == 1 && g_draw[0].lasting == !k);
        CHECK(Tex_LiquidChip(entry, k ? 0.7f : 0.0f, &frame[k], shift, &sequence));
        CHECK(g_draw[0].shift[0] == shift[0] && g_draw[0].shift[1] == shift[1]);
        for (i = 0; i < 3; i++)
            place[i][k] = corner_of(&g_draw[0], i)->u;
    }
    CHECK(place[0][0] == place[0][1] && place[1][0] == place[1][1] && place[2][0] == place[2][1]);
    width = (float) g_texture[g_draw[0].texture].w;
    {
        const pal_gpu_vertex *a = corner_of(&g_draw[0], 0), *b = corner_of(&g_draw[0], 1);
        const float          *m = f->texSys->uv;
        const float           want = ((a->x - b->x) * m[0] + (a->y - b->y) * m[1] + (a->z - b->z) * m[2]) / (2.0f * width);
        const float           at = (a->x * m[0] + a->y * m[1] + a->z * m[2]) / (2.0f * width);

        CHECK(fabsf(a->u - b->u - want) < 0.001f && fabsf(a->u - at - lrintf(a->u - at)) < 0.001f);
    }
    /* No room for its next picture: the map's own stands in. It is asked for once in a picture, however many faces
     * wear it, and again in the next one. */
    {
        WorldFace   two[2];
        const int   live = g_live;
        float       t = 0.7f;
        int         now = frame[1], stand_in = 0;

        two[0] = two[1] = one;
        while (now == frame[1] || now == frame[0])
            (void) Tex_LiquidChip(entry, t += 0.01f, &now, shift, &sequence);
        for (k = 0; k < 3; k++) {
            g_refuse = k < 2;
            g_asked = 0;
            Gpu_Begin(map, 4u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, t);
            Gpu_World(two, 2);
            Gpu_End();
            Gpu_Show(NULL, 0, 0);
            CHECK(g_asked == 1 && g_picture.draws == 1 && g_live == live + (k == 2));
            if (k < 2)
                stand_in = g_draw[0].texture;
        }
        CHECK(stand_in > 0 && g_draw[0].texture > 0 && g_draw[0].texture != stand_in);
    }
    /* A picture every 8 steps of the clock's 2 * speed a second, eight of them, then the first again */
    for (i = 0, k = 0; i < 4000; i++) {
        int now;

        (void) Tex_LiquidChip(entry, (float) i * 0.01f, &now, shift, &sequence);
        k += now != frame[0];
        CHECK(now >= 0 && now < LIQUID_GPU_FRAMES && (now == frame[0] || now == (frame[0] + 1) % LIQUID_GPU_FRAMES ||
              i == 0));
        frame[0] = now;
    }
    CHECK(k > 16);
    /* Refused while the map is made: when it comes, the face's corners are for its size, not for the one assumed then. */
    Gpu_Forget();
    for (k = 0; k < 2; k++) {
        g_refuse = k == 0;
        one.brush = 0;
        Gpu_Begin(map, 4u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        Gpu_World(&one, 1);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        CHECK(g_picture.draws == 1 && (g_draw[0].texture > 0) == (k == 1));
    }
    {
        const pal_gpu_vertex *a = corner_of(&g_draw[0], 0), *b = corner_of(&g_draw[0], 1);
        const float          *m = f->texSys->uv;

        CHECK(fabsf(a->u - b->u - ((a->x - b->x) * m[0] + (a->y - b->y) * m[1] + (a->z - b->z) * m[2]) / (2.0f * width)) < 0.001f);
    }
    Gpu_Forget();
    Map_Free(map);
}

static void test_sprites(const Map *map)
{
    static uint8_t px[64 * 48];
    SpriteFrame    pic = { 48, 64, 0, 0, px, 64 * 48 };
    const Ren_Vec3 at[4] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 } };
    const float    dark[3] = { 0.0f, 100.0f, 400.0f }, half[3] = { 10.0f, 20.0f, 30.0f };
    uint8_t        tint[256];
    int            i, live, twice = 0;
    uint32_t       same;

    for (i = 0; i < 256; i++)
        tint[i] = (uint8_t) (i ^ 1);
    memset(px, 7, sizeof px);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);       /* the map's textures are there */
    Gpu_End();
    for (i = 0; i < 2; i++) {             /* no room for its texture, then some */
        g_refuse = i == 0;
        Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        Gpu_Sprite(9, 9, &pic, NULL, 0, at, 0, dark, 0, 255);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        CHECK(g_picture.draws == i);
    }
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    live = g_live;
    Gpu_Sprite(3, 5, &pic, NULL, 0, at, 0, dark, 0, 255);
    Gpu_Sprite(3, 5, &pic, NULL, 0, at, 1, half, 1, 150);
    Gpu_Sprite(3, 5, &pic, tint, 2, at, 0, half, 1, 255);
    Gpu_Sprite(3, 5, &pic, tint, 2, at, 0, half, 1, 255);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_live == live + 2);            /* the same picture is one texture, tinted another */
    CHECK(g_picture.draws == 3);          /* the last two are one draw */
    CHECK(g_draw[0].blend == PAL_GPU_CUT && g_draw[1].blend == PAL_GPU_BLEND && g_draw[2].count == 12);
    CHECK(g_draw[0].model == PAL_GPU_PLAIN && g_draw[0].texture == g_draw[1].texture &&
          g_draw[2].texture != g_draw[0].texture);
    CHECK(g_texture[g_draw[0].texture].w == 64 && g_texture[g_draw[0].texture].h == 64 &&
          g_texture[g_draw[0].texture].flags == 3u);
    CHECK(g_texture[g_draw[0].texture].pixels != g_texture[g_draw[2].texture].pixels);
    for (i = 0, same = 0; i < 64 * 64; i++)          /* 7 everywhere, beside the 48 columns too */
        same = same * 31u + 7u;
    CHECK(g_texture[g_draw[0].texture].pixels == same);
    CHECK(g_vertex[0].u == 0.0f && g_vertex[1].u == 0.75f && g_vertex[4].u == 0.75f && g_vertex[5].u == 0.0f);
    CHECK(g_vertex[0].rgba[0] == 49 && g_vertex[0].rgba[2] == 255 && g_vertex[0].rgba[3] == 255);
    CHECK(g_vertex[4].rgba[0] == 10 && g_vertex[4].rgba[2] == 30 && g_vertex[4].rgba[3] == 150);
    /* More pictures than there is room for: old ones go, those of this picture stay (PAL_Gpu_Show looks) */
    pic.width = pic.height = 0;
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_Sprite(4, 0, &pic, NULL, 0, at, 0, dark, 0, 255);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.draws == 0 && g_live == live + 2);
    pic.width = 48;
    pic.height = 64;
    for (i = 0; i < 3000; i++) {
        if (i % 100 == 0)
            Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
        Gpu_Sprite(i % 700, i / 700 + 6, &pic, NULL, 0, at, 0, dark, 0, 255);
        if (i % 100 == 99) {
            Gpu_End();
            Gpu_Show(NULL, 0, 0);
        }
    }
    CHECK(g_live - live <= 1024 && g_live - live > 100);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    for (i = 0; i < 1500; i++)            /* too many for one picture: none loses its texture */
        Gpu_Sprite(i % 700, i / 700 + 20, &pic, NULL, 0, at, 0, dark, 0, 255);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(Gpu_Stats()->sprites > 900 && g_picture.draws == Gpu_Stats()->sprites);
    for (i = 0; i < g_picture.draws; i++)
        twice += g_texture[g_draw[i].texture].flags == 99u ? 1 : (g_texture[g_draw[i].texture].flags = 99u, 0);
    CHECK(twice == 0);
    CHECK(g_twice == 0);
}

/* The faces with the game's own things between Gpu_Static and Gpu_Join, and without: the same triangles in the
 * same states, whoever did them, also when liquids want textures that are not there yet. */
static void test_beside(const char *name)
{
    Map      *map = Map_Load(name);
    Triangle *was = malloc(100000 * sizeof *was), *is = malloc(100000 * sizeof *is);
    GpuLight  light[2];
    int       turn, step, waits = 0, asked = 0;

    CHECK(map != NULL);
    if (map == NULL)
        return;
    for (step = 0; step < 24; step++) {
        const MapFace  *f = &map->faces[(uint32_t) step * 997u % map->faceCount];
        const Ren_View *v = look_from(0.5f * (f->mins[0] + f->maxs[0]) - 300.0f, 0.5f * (f->mins[1] + f->maxs[1]),
                                      0.5f * (f->mins[2] + f->maxs[2]) + 60.0f);
        int             n[2] = { 0, 0 }, late[2], i, k;

        GpuLight_Set(&light[0], f->mins, 250.0f, 0xff804064u, 128u);
        GpuLight_Set(&light[1], f->maxs, 150.0f, 0x64u, 3u);
        for (turn = 0; turn < 2; turn++) {
            Triangle *t = turn ? is : was;

            if (turn == 0) {              /* a picture at the beginning; the next one's liquids are not there yet */
                Gpu_Forget();
                Gpu_Begin(map, 40u, v, light, 2, 0.0f);
                Gpu_End();
                Gpu_Show(NULL, 0, 0);
            }
            Gpu_Begin(map, 40u, v, light, 2, 0.37f * (float) step + 0.21f);
            g_lates = 0;
            asked -= g_asked;
            Gpu_Static(keep_late, NULL, NULL, 0);
            for (i = 0; turn && i < 1500; i++)
                Gpu_Particle(100.0f + (float) (i % 90), 80.0f, 200.0f, 1.0f, 9, 255);
            Gpu_Join();
            asked += g_asked;
            late[turn] = g_lates;
            for (i = 0; i < g_lates && i < 200; i++)
                Gpu_Face(g_late[i], 0, 150);
            Gpu_End();
            Gpu_Show(NULL, 0, 0);
            for (i = 0; i < g_picture.draws; i++)
                for (k = 0; g_draw[i].model == PAL_GPU_LIT && k < g_draw[i].count && n[turn] < 100000; k += 3) {
                    const pal_gpu_vertex *a = corner_of(&g_draw[i], k), *b = corner_of(&g_draw[i], k + 1),
                                         *c = corner_of(&g_draw[i], k + 2);

                    t[n[turn]].key = point(a->x, a->y, a->z) + point(b->x, b->y, b->z) + point(c->x, c->y, c->z);
                    t[n[turn]].what = 0;
                    t[n[turn]++].lights = g_draw[i].lights << 4 | g_draw[i].blend;
                }
        }
        qsort(was, (size_t) n[0], sizeof *was, by_key);
        qsort(is, (size_t) n[1], sizeof *is, by_key);
        CHECK(n[0] == n[1] && late[0] == late[1] && memcmp(was, is, (size_t) n[0] * sizeof *was) == 0);
        waits += n[0];
    }
    printf("beside: %s, %d triangles alike, %d textures wanted meanwhile%s\n", name, waits, asked, PAL_Jobs_Helper() ? ", with a helper" : "");
    CHECK(waits > 5000 && asked > 0);
    Gpu_Forget();
    Map_Free(map);
    free(was);
    free(is);
}

#ifdef PAL_JOBS_PTHREAD
static void *helper(void *unused) { (void) unused; jobs_run(); return NULL; }
#endif

int main(int argc, char **argv)
{
    Map        *map = NULL;
    GpuLight    light[2];
    const float at[3] = { 1203.0f, 1561.0f, 500.0f };
    WorldFace   door = { 0 };
    long        lit[3] = { 0, 0, 0 };
    int         i, k, liquids = 0, cut = 0, full = 0;

    if (argc < 3) {
        printf("usage: gpu_scene_selftest TNP.VPK MAPS.VPK\n");
        return 2;
    }
#ifdef PAL_JOBS_PTHREAD
    pthread_t second;

    jobs_start();
    CHECK(pthread_create(&second, NULL, helper, NULL) == 0);
#endif
    CHECK(Resource_Init(argv[1]) == RESOURCE_OK && Resource_Mount(argv[2]) >= 0);
    CHECK(Zone_Create("main", 64u << 20) != NULL && Tex_Init() == TEX_OK);
    CHECK(!Gpu_On());
    CHECK(Gpu_Start() == 1 && Gpu_On() && g_open);
    Gpu_Forget();                         /* nothing to forget yet */

    test_fit();
    CHECK((map = Map_Load("MAPS\\MISSION.VBM")) != NULL);
    if (map == NULL)
        return 1;
    memset(light, 0, sizeof light);
    GpuLight_Set(&light[0], at, 200.0f, 0x00c80064u, 128u);
    GpuLight_Set(&light[1], at, 20000.0f, 0x64u, 128u);     /* the whole map, but not its brushes */
    test_world(map, light, 2);
    CHECK(g_picture.lights == 2 && fabsf(g_picture.light[0].rgb[1] - 200.0f / 255.0f) < 0.001f &&
          g_picture.light[1].rgb[2] == 1.0f && g_picture.light[0].reach == light[0].reach);
    CHECK(g_picture.ambient == 32.0f / 255.0f && g_picture.gamma[32] == 49);
    for (i = 0; i < g_picture.draws; i++) {
        CHECK(g_draw[i].light == 0);      /* the original's look has no light textures */
        liquids += g_draw[i].shift[0] != 0.0f || g_draw[i].shift[1] != 0.0f;
        full += g_draw[i].lights == 0;
    }
    CHECK(liquids == 0 && full > 0 && full < g_picture.draws);
    /* the note's 5 bits, cut; index 0 a hole */
    for (i = 1; i < PAL_GPU_TEXTURES && !g_texture[i].live; i++) { }
    for (k = 0; k < 256; k++)
        cut += memcmp(g_texture[i].rgba[k], (uint8_t[4]) { 0, 0, 0, 0 }, 4) == 0;
    CHECK(cut == 1 && g_texture[i].rgba[0][3] == 0);
    for (k = 1, cut = 0; k < 256; k++)
        cut += g_texture[i].rgba[k][0] != (Tex_Palette()[k * 3] >> 3) * 255 / 31;
    CHECK(cut == 0);
    for (i = 1, k = 0; i < PAL_GPU_TEXTURES; i++)
        k += g_texture[i].live && g_texture[i].loaded != (1 << g_texture[i].mips) - 1;
    CHECK(k == 0);
    Gpu_Forget();
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    for (i = 1, k = 0; i <= Gpu_Stats()->textures; i++)       /* the map's; the liquids' come after them */
        if (g_texture[i].live) {          /* mips down to 8 texels, four at most: 32 x 32 has three */
            const int side = g_texture[i].w < g_texture[i].h ? g_texture[i].w : g_texture[i].h;

            CHECK(g_texture[i].mips == (side >= 64 ? 4 : side >= 32 ? 3 : side >= 16 ? 2 : 1));
            k += side == 32 || side == 16;
        }
    CHECK(k > 0);

    Gpu_SetLook(GPU_LOOK_COMBINED);       /* the light textures come, everything else as before */
    test_world(map, light, 2);
    for (i = 0, k = 0; i < g_picture.draws; i++) {
        k += g_draw[i].light != 0;
    }
    CHECK(k > g_picture.draws / 2);
    /* GAMMA for the texels: colour 30 goes through the table that light goes through; a new GAMMA, new textures */
    Gpu_SetTexelGamma(1);
    for (k = 0; k < 2; k++) {
        Gpu_SetGamma(k ? 0.5f : 0.8f, 0.5f, 0.5f);
        Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), light, 2, 0.0f);
        Gpu_End();
        Gpu_Show(NULL, 0, 0);
        for (i = 1; i < PAL_GPU_TEXTURES && !(g_texture[i].live && g_texture[i].loaded); i++) { }
        CHECK(g_texture[i].rgba[30][0] == g_picture.gamma[Tex_Palette()[90]] && g_texture[i].rgba[0][3] == 0);
    }
    Gpu_SetGamma(0.8f, 0.5f, 0.5f);
    Gpu_SetTexelGamma(0);
    /* twice the light: a corner without a light texture, a lamp; back again */
    Gpu_SetBrightness(2.0f);
    Gpu_SetLook(GPU_LOOK_ORIGINAL);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), light, 2, 0.0f);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(fabsf(g_picture.light[0].rgb[1] - 400.0f / 255.0f) < 0.001f);
    for (i = 0; i < g_lastings; i++)
        lit[0] += g_lasting[i].rgba[0];
    Gpu_SetBrightness(1.0f);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), light, 2, 0.0f);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    for (i = 0; i < g_lastings; i++) {
        lit[1] += g_lasting[i].rgba[0];
        lit[2] += g_lasting[i].rgba[0] * 2 < 255 ? g_lasting[i].rgba[0] * 2 : 255;
    }
    CHECK(lit[0] == lit[2] && lit[1] < lit[0]);
    Gpu_SetLook(GPU_LOOK_COMBINED);
    test_walk(map);
    test_depth(map);
    test_depth_fit(map);
    test_still(map);
    test_changed(map);
    test_full(map);
    test_stale(map);
    test_no_page(map);
    test_sprites(map);
    k = g_live;
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    for (i = 0; i < 2000; i++)            /* more draws than there is room for */
        Gpu_Face(&map->faces[i], 0, i & 1 ? 255 : 150);
    Gpu_Particle(10.0f, 10.0f, 100.0f, 2.0f, 30, 128);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.draws > 1800 && g_draw[0].blend == PAL_GPU_BLEND && g_draw[1].blend == PAL_GPU_CUT);
    CHECK(g_live == k);
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), light, 2, 0.0f);
    Gpu_Face(&map->faces[0], 0, 150);
    Gpu_Face(&map->faces[0], 1, 150);     /* no moving light on a brush */
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK((g_draw[0].lights & 2) != 0 && g_draw[1].lights == 0);
    door.face = &map->faces[map->polyobjs[0].startFace];      /* a door that has moved is where it is now */
    door.brush = 1;
    door.face->vertices[0]->x += 10.0f;
    Gpu_Begin(map, 1u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_World(&door, 1);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.draws == 1);
    for (i = 0, k = 0; i < g_draw[0].count; i++)
        k += corner_of(&g_draw[0], i)->x == door.face->vertices[0]->x &&
             corner_of(&g_draw[0], i)->y == door.face->vertices[0]->y;
    CHECK(k > 0);

    /* Particles and a line: where they are on the screen. Half a pixel of 480 rows is 200/480 of ours. */
    Gpu_Begin(map, 1u, look_from(100.0f, 200.0f, 300.0f), NULL, 0, 0.0f);
    Gpu_Particle(10.0f, 20.0f, 100.0f, 1.5f, 30, 128);
    Gpu_Particle(10.0f, 20.0f, 100.0f, 2.0f, 30, 255);
    Gpu_Line((const float[3]) { 200.0f, 200.0f, 300.0f }, (const float[3]) { 200.0f, 200.0f, 350.0f }, 30);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_picture.draws == 2 && g_draw[0].blend == PAL_GPU_BLEND && g_draw[0].count == 3 &&
          g_draw[1].blend == PAL_GPU_SOLID && g_draw[1].count == 12 + 6);
    for (i = 0; i < 9; i++) {
        /* right and down from the middle, in the half size: sideways a pixel is 5/6 as wide as high on 4:3 */
        static const float shape[9][2] = { { -1.0f, 1.0f }, { 0.0f, -1.0f }, { 1.0f, 1.0f }, { 0.0f, -1.0f }, { 1.0f, -0.5f },
                                           { 1.0f, 0.5f }, { 0.0f, 1.0f }, { -1.0f, 0.5f }, { -1.0f, -0.5f } };
        const float         half = (i < 3 ? 1.5f : 2.0f) * 200.0f / 480.0f;
        const pal_gpu_vertex *v = &g_vertex[i];
        const float         w = v->x - 100.0f;
        const float         x = 160.0f - (v->y - 200.0f) / w * g_picture.scale[0] * 160.0f;
        const float         y = 100.0f - (v->z - 300.0f) / w * g_picture.scale[1] * 100.0f;

        CHECK(fabsf(w - 100.0f) < 0.01f && fabsf(y - 20.0f - shape[i][1] * half) < 0.01f &&
              fabsf(x - 10.0f - shape[i][0] * half * 1.2f) < 0.01f);
    }
    {
        /* two of 480 rows: 1/120 of the half height */
        const pal_gpu_vertex *v = &g_vertex[9];

        CHECK(fabsf(fabsf(v[0].y - v[3].y) / 100.0f * g_picture.scale[0] * 320.0f / 2.0f - 200.0f * 2.0f / 480.0f *
                    g_picture.scale[0] * 160.0f / (g_picture.scale[1] * 100.0f)) < 0.02f);
    }
    /* A line from behind the eye begins where the picture does, 20 in front of it; behind it there is none */
    Gpu_Begin(map, 1u, look_from(100.0f, 200.0f, 300.0f), NULL, 0, 0.0f);
    Gpu_Line((const float[3]) { 0.0f, 250.0f, 300.0f }, (const float[3]) { 200.0f, 250.0f, 300.0f }, 30);
    Gpu_Line((const float[3]) { 0.0f, 250.0f, 300.0f }, (const float[3]) { 100.0f, 200.0f, 350.0f }, 30);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(g_shownVertices == 4 && fabsf(g_vertex[0].x - 120.0f) < 0.01f && fabsf(g_vertex[1].x - 200.0f) < 0.01f);
    CHECK(fabsf(fabsf(g_vertex[0].z - g_vertex[3].z) * 5.0f - fabsf(g_vertex[1].z - g_vertex[2].z)) < 0.01f);
    Gpu_Forget();
    CHECK(g_live == 0 && g_twice == 0);
    Gpu_Forget();
    Map_Free(map);

    /* NUCLEAR's shipped corner of face 6710 (d3d-mode.md, 7) in the picture's data */
    Gpu_SetLook(GPU_LOOK_ORIGINAL);
    CHECK((map = Map_Load("MAPS\\NUCLEAR.VBM")) != NULL);
    Gpu_Begin(map, 3u, look_from(0.0f, 0.0f, 0.0f), NULL, 0, 0.0f);
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    CHECK(has_corner(-2240.0f, 1688.0f, 112.0f, 212, 15, 15) > 0);
    Gpu_Forget();
    Map_Free(map);
    test_glow();
    test_liquid();
    test_sequence();
    for (k = 0; k < 2; k++) {             /* a third argument: every map, else the worst ones */
        static const char *const maps[] = { "CAMPUS", "DOWNTOWN", "BAMC", "COMPANY", "MISSION", "MDEPOT", "MALL", "MCC", "CATHEDRA",
            "COLOSSUS", "DOME", "GENERATE", "ILABS", "KAW1", "KAW2", "KAW3", "NUCLEAR", "PRISON", "PROVING", "RIVER", "SEWER",
            "TRANSIT", "ZOO" };
        char name[40];

        Gpu_SetLook(k ? GPU_LOOK_COMBINED : GPU_LOOK_ORIGINAL);
        for (i = 0; i < (argc > 3 ? 23 : 1); i++) {
            snprintf(name, sizeof name, "MAPS\\%s.VBM", maps[i]);
            test_room(name);
        }
    }
    test_beside("MAPS\\MISSION.VBM");
    test_beside("MAPS\\SEWER.VBM");
    printf("most of all: %d draws, %d triangles, %d corners\n", g_most[0], g_most[1], g_most[2]);
    CHECK(g_most[0] < 1000 && g_most[1] < 21000 && g_most[2] < 13000);   /* 3072; and on the 3DS 28672, 16384 */

    Gpu_Stop();
    CHECK(!Gpu_On() && !g_open && g_live == 0);
    Gpu_Stop();

    /* A chip that takes one light for a draw: the stronger one, on every face */
    g_lightsMost = 1;
    CHECK(Gpu_Start() == 1 && (map = Map_Load("MAPS\\MISSION.VBM")) != NULL);
    GpuLight_Set(&light[0], at, 200.0f, 0x64646464u, 128u);
    GpuLight_Set(&light[1], at, 200.0f, 0xffffff64u, 128u);
    Gpu_Begin(map, 9u, look_from(0.0f, 0.0f, 0.0f), light, 2, 0.0f);
    Gpu_Static(keep_late, NULL, NULL, 0);
    Gpu_Join();
    Gpu_End();
    Gpu_Show(NULL, 0, 0);
    for (i = 0, k = 0; i < g_picture.draws; i++) {
        CHECK(g_draw[i].lights == 0 || g_draw[i].lights == 2);
        k += g_draw[i].lights == 2;
    }
    CHECK(k > 0);
    Gpu_Forget();
    Map_Free(map);
    Gpu_Stop();
    CHECK(g_live == 0);
#ifdef PAL_JOBS_PTHREAD
    jobs_quit();
    pthread_join(second, NULL);
#endif
    printf("gpu_scene_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
