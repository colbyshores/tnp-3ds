/*
 * gpu_light_selftest.c - the numbers of the GPU renderer that need no GPU: contrast stretch, gamma, triangles,
 * corner, sprite and moving light, and the places and shapes of the light textures.
 *
 * Usage: gpu_light_selftest [TNP.VPK MAPS.VPK]      with the packs also NUCLEAR's shipped values
 *
 * Provenance: original.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu/gpu_atlas.h"
#include "gpu/gpu_light.h"
#include "pal.h"
#include "resource/resource.h"
#include "tex/tex.h"
#include "zone/zone.h"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; \
    printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

static int near(float a, float b) { return fabsf(a - b) < 0.01f; }

/* Worked out by hand: 6 corners at 51, 2 at 60, 1 at 90 (its channels 80, 90, 100), 1 at 255. The crowd
 * of 6 is counted as 2, so the sums are 2, 4, 5, 6, over 7. */
static void test_stretch(void)
{
    static const uint8_t rgb[10][3] = {
        { 51, 51, 51 }, { 51, 51, 51 }, { 51, 51, 51 }, { 51, 51, 51 }, { 51, 51, 51 }, { 51, 51, 51 },
        { 60, 60, 60 }, { 60, 60, 60 }, { 80, 90, 100 }, { 255, 255, 255 } };
    GpuStretch s;
    uint8_t    t[256];

    memset(&s, 0, sizeof s);
    GpuLight_Count(&s, rgb[0], 10);
    GpuLight_Stretch(&s, t);
    CHECK(t[0] == 0 && t[50] == 0);
    CHECK(t[51] == 2 * 255 / 7 && t[59] == 2 * 255 / 7);
    CHECK(t[60] == 4 * 255 / 7 && t[89] == 4 * 255 / 7);
    CHECK(t[90] == 5 * 255 / 7 && t[254] == 5 * 255 / 7);
    CHECK(t[255] == 6 * 255 / 7);
    memset(&s, 0, sizeof s);              /* no colours at all */
    GpuLight_Stretch(&s, t);
    CHECK(t[0] == 0 && t[255] == 0);
}

/* The defaults, as Tex_PresentPalette makes them. (The note has one less for each: it chops where the
 * port, as 0x43e510 does outside of a picture, rounds.) */
static void test_gamma(void)
{
    uint8_t t[256];
    float   slope, base;
    int     i, worst = 0;

    GpuLight_Gamma(0.8f, 0.5f, 0.5f, t);
    CHECK(t[32] == 49 && t[64] == 85 && t[128] == 148 && t[255] == 255);
    CHECK(GpuLight_Final(0.0f, t) == 49 && GpuLight_Final(-5.0f, t) == 49 && GpuLight_Final(1000.0f, t) == 255);
    CHECK(GpuLight_Final(63.6f, t) == 85);
    GpuLight_Line(t, &slope, &base);
    for (i = 32; i < 256; i++) {
        const int d = abs((int) lrintf(slope * (float) i + base) - t[i]);

        if (d > worst)
            worst = d;
    }
    printf("gamma as a straight line: %.3f * c + %.1f, off by %d at most\n", (double) slope, (double) base, worst);
    CHECK(worst <= 8);
}

/* A face of up to 8 corners in the plane z = 0. */
static MapVertex  g_v[8];
static MapVertex *g_vp[8];
static uint8_t    g_rgb[8 * 3];
static MapFace face_of(const float (*xy)[2], int n)
{
    MapFace f;
    int     i;

    memset(&f, 0, sizeof f);
    for (i = 0; i < n; i++) {
        g_v[i].x = xy[i][0];
        g_v[i].y = xy[i][1];
        g_v[i].z = 0.0f;
        g_vp[i] = &g_v[i];
    }
    f.vertexCount = (uint16_t) n;
    f.vertices = g_vp;
    f.vertexColors = g_rgb;
    return f;
}

static float area(const uint8_t t[3])
{
    const MapVertex *a = &g_v[t[0]], *b = &g_v[t[1]], *c = &g_v[t[2]];

    return 0.5f * fabsf((b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y));
}

static void test_triangles(void)
{
    /* the corner (0,0) has the largest triangle (50); what is left is one of 5 */
    static const float four[4][2] = { { 0, 0 }, { 10, 0 }, { 6, 5 }, { 0, 10 } };
    static const float six[6][2] = { { 0, 0 }, { 4, -1 }, { 9, 1 }, { 10, 6 }, { 5, 9 }, { 1, 6 } };
    uint8_t            t[6][3];
    MapFace            f = face_of(four, 4);
    float              sum = 0.0f;
    int                i, k, used[6] = { 0 };

    GpuLight_Triangles(&f, t);
    CHECK((t[0][0] == 0) + (t[0][1] == 0) + (t[0][2] == 0) == 1 && near(area(t[0]), 50.0f));
    CHECK(t[1][0] != 0 && t[1][1] != 0 && t[1][2] != 0 && near(area(t[1]), 5.0f));
    f = face_of(six, 6);
    GpuLight_Triangles(&f, t);
    for (i = 0; i < 4; i++)
        for (sum += area(t[i]), k = 0; k < 3; k++)
            used[t[i][k]]++;
    CHECK(near(sum, 69.0f));              /* the whole of it, nothing twice */
    CHECK(used[0] && used[1] && used[2] && used[3] && used[4] && used[5]);
}

static void test_light(void)
{
    static const float square[4][2] = { { 0, 0 }, { 100, 0 }, { 100, 100 }, { 0, 100 } };
    static uint8_t     dim[4 * 3] = { 10, 20, 30, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    const float        here[3] = { 0.0f, 0.0f, 0.0f }, far[3] = { 200.0f, 0.0f, 0.0f };
    const float        lo[3] = { 100.0f, -10.0f, -10.0f }, hi[3] = { 200.0f, 10.0f, 10.0f };
    MapFace            f = face_of(square, 4);
    MapDimmer          dimmer;
    MapDimRef          ref = { &dimmer, NULL };
    GpuLight           l;
    uint8_t            table[256];
    float              c[3] = { 1.0f, 2.0f, 3.0f }, q[3] = { 50.0f, 0.0f, 0.0f };
    int                i;

    for (i = 0; i < 256; i++)
        table[i] = (uint8_t) (255 - i);
    /* 0xRRGGBBii; the reach is 1.5 radii and up to 32 off below 150, up to 128 above; 0 = white */
    GpuLight_Set(&l, here, 96.0f, 0x64c80a40u, 0u);
    CHECK(l.rgb[0] == 100.0f && l.rgb[1] == 200.0f && l.rgb[2] == 10.0f && l.radius == 96.0f);
    CHECK(l.reach == 144.0f - 32.0f);
    GpuLight_Set(&l, here, 96.0f, 0x64c80a40u, 63u);
    CHECK(l.reach == 144.0f + 31.0f);
    GpuLight_Set(&l, here, 128.0f, 0x000000ffu, 255u);
    CHECK(l.reach == 192.0f + 127.0f && l.rgb[0] == 255.0f && l.rgb[2] == 255.0f);
    /* half the reach away: three quarters */
    GpuLight_Set(&l, here, 100.0f, 0x64c80a40u, 32u);
    GpuLight_Add(c, &l, 100.0f, q);
    CHECK(near(c[0], 76.0f) && near(c[1], 152.0f) && near(c[2], 10.5f));
    GpuLight_Add(c, &l, 100.0f, far);
    CHECK(near(c[0], 76.0f));
    CHECK(GpuLight_Reaches(&l, lo, hi) && l.reach == 150.0f);
    l.reach = 99.0f;
    CHECK(!GpuLight_Reaches(&l, lo, hi));
    /* a corner: the table, then its dimmer's colour by its strength */
    memset(g_rgb, 200, sizeof g_rgb);
    f.dimCount = 1;
    f.dims = &ref;
    f.dimColors = dim;
    dimmer.intensity = 0.5f;
    GpuLight_Corner(c, &f, 0, table);
    CHECK(near(c[0], 60.0f) && near(c[1], 65.0f) && near(c[2], 70.0f));
    GpuLight_Corner(c, &f, 1, table);
    CHECK(near(c[0], 55.0f));
    f.dimCount = 0;
    f.vertexColors = NULL;
    GpuLight_Corner(c, &f, 1, table);
    CHECK(c[0] == 175.0f);
    /* a sprite: over nothing 150; on a corner that corner; else by 1/d2, here 1/2500 twice, 1/12500 twice */
    f.vertexColors = g_rgb;
    memset(g_rgb, 255 - 100, 6);
    memset(g_rgb + 6, 255 - 40, 6);
    GpuLight_Sprite(c, NULL, table, q, q, 0, &l, 0);
    CHECK(c[0] == 150.0f);
    GpuLight_Sprite(c, &f, table, here, here, 0, &l, 0);
    CHECK(near(c[0], 100.0f));
    GpuLight_Sprite(c, &f, table, q, q, 0, &l, 0);
    CHECK(near(c[0], (100.0f * 5.0f + 40.0f) / 6.0f));
    /* glowing: 150 more, or 50 and the moving light, which has the plain radius here */
    GpuLight_Sprite(c, NULL, table, q, q, 1, &l, 0);
    CHECK(near(c[0], 300.0f));
    GpuLight_Sprite(c, NULL, table, q, q, 1, &l, 1);
    CHECK(near(c[0], 275.0f) && near(c[1], 350.0f));
    /* the reach that flickers says whether there is a light, the plain radius how much: 120 away, reach 150, r 100 */
    l.reach = 150.0f;
    {
        const float away[3] = { l.at[0] + 120.0f, l.at[1], l.at[2] };

        GpuLight_Sprite(c, NULL, table, away, away, 1, &l, 1);
        CHECK(near(c[0], 200.0f) && near(c[1], 200.0f));
        l.reach = 110.0f;
        GpuLight_Sprite(c, NULL, table, away, away, 1, &l, 1);
        CHECK(near(c[0], 300.0f));
    }
    /* as measured on the original, r 96 and R held at 144: 50 up to 140 away, 150 from 148 on. The distance is the
     * origin's; with the middle nearer or farther than R nothing changes, and the middle says how much is added */
    {
        static const float far[4] = { 90.0f, 140.0f, 148.0f, 160.0f };
        int                i, middle;

        l.radius = 96.0f;
        l.reach = 144.0f;
        for (i = 0; i < 4; i++)
            for (middle = 0; middle < 3; middle++) {
                const float origin[3] = { l.at[0] + far[i], l.at[1], l.at[2] };
                const float at[3] = { l.at[0] + (middle == 0 ? 100.0f : middle == 1 ? 143.0f : 200.0f), l.at[1], l.at[2] };

                GpuLight_Sprite(c, NULL, table, at, origin, 1, &l, 1);
                CHECK(near(c[0], far[i] < 144.0f ? 200.0f : 300.0f));
            }
        {
            const float at[3] = { l.at[0] + 48.0f, l.at[1], l.at[2] };       /* half of r: three quarters */
            const float in[3] = { l.at[0] + 140.0f, l.at[1], l.at[2] }, out[3] = { l.at[0] + 148.0f, l.at[1], l.at[2] };

            GpuLight_Sprite(c, NULL, table, at, in, 0, &l, 1);
            CHECK(near(c[0], 150.0f + 0.75f * l.rgb[0]) && near(c[1], 150.0f + 0.75f * l.rgb[1]));
            GpuLight_Sprite(c, NULL, table, at, out, 0, &l, 1);
            CHECK(c[0] == 150.0f && c[1] == 150.0f);
        }
    }
}

static void test_shapes(void)
{
    static const float square[4][2] = { { 0, 0 }, { 32, 0 }, { 32, 32 }, { 0, 32 } };
    static MapTexSys   sys;
    MapFace            f = face_of(square, 4);
    uint8_t            samples[9], out[9], bright[128], same[256];
    const float        p[3] = { 8.0f, 40.0f, 0.0f };
    float              s[2], hue[3];
    GpuBright          learn;
    uint8_t            tri[4][3];
    int                i, rising = 1;

    sys.uv[0] = 1.0f;                     /* a texel a unit: a sample every 16 */
    sys.uv[4] = 1.0f;
    f.texSys = &sys;
    f.lightWidth = f.lightHeight = 3;
    GpuAtlas_Sample(&f, p, s);
    CHECK(near(s[0], 0.5f) && near(s[1], 2.0f));       /* held inside */
    /* Brightness learnt from corners: samples 40, 40, 60 and 90. The means of the channels, none under 32, are
     * 60, 242/3, 40 and 200; so 40 has 211/3, 60 less than that: together 542/9; 65 is half way to 90. */
    memset(samples, 0, sizeof samples);
    samples[0] = samples[2] = 40;
    samples[8] = 60;
    samples[6] = 90;
    memset(g_rgb + 0, 60, 3);
    g_rgb[3] = 150; g_rgb[4] = 60; g_rgb[5] = 0;
    memset(g_rgb + 6, 40, 3);
    memset(g_rgb + 9, 200, 3);
    for (i = 0; i < 256; i++)
        same[i] = (uint8_t) i;
    memset(&learn, 0, sizeof learn);
    GpuAtlas_Learn(&learn, &f, samples, same);
    CHECK(learn.count[40] == 2 && learn.count[60] == 1 && learn.count[90] == 1 && learn.sum[40] == 422);
    GpuAtlas_Brightness(&learn, bright);
    CHECK(bright[40] == 60 && bright[0] == 60 && bright[90] == 200 && bright[127] == 200);
    CHECK(bright[65] == 130);
    for (i = 1; i < 128; i++)
        rising = rising && bright[i] >= bright[i - 1];
    CHECK(rising);
    CHECK(near(GpuAtlas_Hue(g_rgb + 3, same, hue), 242.0f / 450.0f));
    CHECK(near(hue[0], 1.0f) && near(hue[1], 0.4f) && near(hue[2], 32.0f / 150.0f));
    CHECK(near(GpuAtlas_Hue(g_rgb, same, hue), 1.0f) && near(hue[1], 1.0f));
    /* hue x texel has the brightness as its mean: at the coloured corner 60 / (242/450), half way 60 / 0.769 */
    GpuLight_Triangles(&f, tri);
    GpuAtlas_Shape(&f, samples, bright, same, (const uint8_t (*)[3]) tri, 1.0f, out);
    CHECK(out[0] == 60 && out[2] == 112 && out[1] == 78 && out[6] == 200 && out[5] == 78);
    /* brighter light: where a channel would pass 255 the texel ends, for all channels alike */
    GpuAtlas_Shape(&f, samples, bright, same, (const uint8_t (*)[3]) tri, 2.0f, out);
    CHECK(out[0] == 120 && out[2] == 223 && out[6] == 255);
    GpuAtlas_Shape(&f, samples, bright, same, (const uint8_t (*)[3]) tri, 3.0f, out);
    CHECK(out[2] == 255);
    memset(&learn, 0, sizeof learn);      /* nothing to learn from: twice the sample */
    GpuAtlas_Brightness(&learn, bright);
    CHECK(bright[50] == 100);
}

/* Every face has its own place, inside its page; those that glow have none. */
static void check_places(const Map *map, const char *name)
{
    static uint8_t used[GPU_PAGES][GPU_PAGE * GPU_PAGE];
    GpuPlace      *place = calloc(map->faceCount, sizeof *place);
    int            pages, twice = 0, out = 0, lost = 0, y, x;
    long           samples = 0;
    uint32_t       i;

    memset(used, 0, sizeof used);
    pages = GpuAtlas_Pack(map, place);
    for (i = 0; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];

        if (f->lightmap == NULL || f->dimCount > 0u) {
            lost += place[i].page != GPU_NOPAGE;
            continue;
        }
        if (place[i].page == GPU_NOPAGE) {
            lost++;
            continue;
        }
        if (place[i].x + f->lightWidth > GPU_PAGE || place[i].y + f->lightHeight > GPU_PAGE ||
            place[i].page >= pages) {
            out++;
            continue;
        }
        samples += f->lightWidth * f->lightHeight;
        for (y = 0; y < f->lightHeight; y++)
            for (x = 0; x < f->lightWidth; x++)
                twice += used[place[i].page][(place[i].y + y) * GPU_PAGE + place[i].x + x]++ != 0;
    }
    printf("%s: %ld samples on %d pages, %.0f %% of the pages used\n", name, samples, pages,
           (double) samples * 100.0 / (double) pages / GPU_PAGE / GPU_PAGE);
    CHECK(pages > 0 && pages <= 2 && lost == 0 && out == 0 && twice == 0);
    free(place);
}

static void test_maps(const char *tnp, const char *maps)
{
    static const char *const name[] = { "MAPS\\NUCLEAR.VBM", "MAPS\\MDEPOT.VBM", "MAPS\\KAW1.VBM" };
    int                      i;

    if (Resource_Init(tnp) != RESOURCE_OK || Resource_Mount(maps) < 0) {
        printf("SKIP: no packs\n");
        return;
    }
    for (i = 0; i < 3; i++) {
        Map     *map;
        uint8_t  t[256];

        CHECK(Zone_Create("main", 16u << 20) != NULL && Tex_Init() == TEX_OK);
        map = Map_Load(name[i]);
        CHECK(map != NULL);
        if (map == NULL)
            return;
        if (i == 0) {                     /* d3d-mode.md 2.2: 51 -> 15, 64 -> 77, 96 -> 173, 128 -> 216, 255 -> 254 */
            GpuLight_MapTable(map, t);
            printf("NUCLEAR: 51 %d, 64 %d, 96 %d, 128 %d, 255 %d\n", t[51], t[64], t[96], t[128], t[255]);
            CHECK(t[51] == 15 && t[64] == 77 && t[96] == 173 && t[128] == 216 && t[255] == 254);
            /* face 6710, NPW01: 123,51,51 -> 212,15,15 */
            CHECK(t[123] == 212);
        }
        check_places(map, name[i]);
        Map_Free(map);
        Tex_Shutdown();
        Zone_Destroy(Zone_Current());
    }
}

/* Four lights at a box, two may stay: by colour and by how near they are. */
static void test_strongest(void)
{
    static const float mins[3] = { 0.0f, 0.0f, 0.0f }, maxs[3] = { 10.0f, 10.0f, 10.0f };
    GpuLight           l[4];
    int                i;

    memset(l, 0, sizeof l);
    for (i = 0; i < 4; i++) {
        l[i].at[0] = 10.0f + 20.0f * (float) i;       /* 0, 20, 40, 60 away */
        l[i].radius = 100.0f / 1.5f;
        l[i].reach = 100.0f;
        l[i].rgb[0] = 100.0f;                         /* 100, 96, 84, 64 */
    }
    CHECK(GpuLight_Strongest(l, 15u, mins, maxs, 4) == 15u && GpuLight_Strongest(l, 0u, mins, maxs, 2) == 0u);
    CHECK(GpuLight_Strongest(l, 15u, mins, maxs, 2) == 3u);
    l[1].reach = 60.0f;                               /* flickering changes nothing: by reach it would be 89 against 91 */
    l[2].reach = 130.0f;
    CHECK(GpuLight_Strongest(l, 15u, mins, maxs, 2) == 3u);
    l[3].rgb[1] = 100.0f;                             /* 128 */
    CHECK(GpuLight_Strongest(l, 15u, mins, maxs, 2) == 9u && GpuLight_Strongest(l, 14u, mins, maxs, 1) == 8u);
    l[1].at[0] = 5.0f;                                /* one without a radius goes first, even inside the box */
    l[1].radius = 0.0f;
    CHECK(GpuLight_Strongest(l, 15u, mins, maxs, 3) == 13u);
}

int main(int argc, char **argv)
{
    test_strongest();
    test_stretch();
    test_gamma();
    test_triangles();
    test_light();
    test_shapes();
    if (argc > 2)
        test_maps(argv[1], argv[2]);
    printf("gpu_light_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
