/*
 * map_header_test.c — the check of the two dead .VBM header fields
 * (Map_SetHeaderCheck, PROJECT-SPEC 3.2.5), on a map made here: one lit square.
 * Needs no assets. The resource layer is replaced by a stub that serves the blob.
 *
 * Provenance: original test code.
 */
#include "map.h"
#include "pal.h"
#include "resource.h"
#include "zone.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t blob[1024];
static size_t  blobLen;
static int     warnings, checks, failures;

#define CHECK(cond, msg) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL: %s  (line %d)\n", msg, __LINE__); } } while (0)

void PAL_Log(const char *msg)
{
    if (strstr(msg, "collDataOffset") != NULL || strstr(msg, "lightMapOffset") != NULL)
        warnings++;
}
void *PAL_Mem_Alloc(size_t n) { return malloc(n); }
void  PAL_Mem_Free(void *p)   { free(p); }
void  PAL_FatalError(const char *msg) { printf("FATAL %s\n", msg); exit(2); }

resource_result Resource_LoadFile(const char *name, void **out, size_t *len)
{
    (void)name;
    *out = malloc(blobLen);
    memcpy(*out, blob, blobLen);
    *len = blobLen;
    return RESOURCE_OK;
}
void Resource_Free(void *buf) { free(buf); }
const char *Resource_StatusText(resource_result r) { (void)r; return "stub"; }

static void i32(size_t at, int32_t v) { uint32_t u = (uint32_t)v; int i; for (i = 0; i < 4; i++) blob[at + (size_t)i] = (uint8_t)(u >> (8 * i)); }
static void i16(size_t at, int v) { blob[at] = (uint8_t)v; blob[at + 1] = (uint8_t)((unsigned)v >> 8); }
static void f32(size_t at, float v) { uint32_t u; memcpy(&u, &v, 4); i32(at, (int32_t)u); }

enum { TEX = 108, VERT = 172, PLANE = 220, TSYS = 236, FACE = 260, LIGHT = FACE + 42 + 20,
       TEXELS = 4 };

static void build(void)
{
    static const float v[4][3] = { { 0, 0, 0 }, { 64, 0, 0 }, { 64, 64, 0 }, { 0, 64, 0 } };
    size_t p = FACE;
    int i, k;

    memset(blob, 0, sizeof blob);
    memcpy(blob, "VBM ", 4);
    i16(4, 10); i16(6, 5);
    blobLen = LIGHT + TEXELS;
    i32(8, (int32_t)blobLen);
    i32(12, 1); i32(16, TEX);                    /* textures   */
    i32(28, 4); i32(32, VERT);                   /* vertices   */
    i32(36, 1); i32(40, PLANE);                  /* planes     */
    i32(44, 1); i32(48, LIGHT); i32(52, FACE);   /* faces      */
    i32(56, 1); i32(60, TSYS);                   /* texsystems */
    i32(104, -1);
    memcpy(blob + TEX, "GREY", 4);
    for (i = 0; i < 4; i++)
        for (k = 0; k < 3; k++) f32(VERT + (size_t)(i * 12 + k * 4), v[i][k]);
    f32(PLANE + 8, 1.0f);
    f32(TSYS, 1.0f); f32(TSYS + 16, 1.0f);
    i16(p, 0); i32(p + 2, 0); i16(p + 6, 0); i16(p + 8, 4); p += 10;
    for (i = 0; i < 4; i++, p += 2) i16(p, i);
    p += 12 + 2;                                 /* colours, no dimmers */
    i16(p, 0); i16(p + 2, 2); i16(p + 4, 2); p += 6 + 20;
    i32(p, LIGHT);
    CHECK(p + 4 == LIGHT, "the face record has the documented length");
    for (i = 0; i < TEXELS; i++) blob[LIGHT + i] = (uint8_t)(40 + 20 * i);
}

/* Load; report what the check said and whether the lightmap is the real one. */
static unsigned load(int *lit)
{
    uint8_t  texel[TEXELS];
    unsigned bits = 0xffffu;
    Map     *m;

    warnings = 0;
    *lit = 0;
    m = Map_Load("maps\\lit.vbm");
    CHECK(m != NULL, Map_LastError());
    if (m == NULL)
        return bits;
    bits = Map_HeaderMismatch(m);
    if (Map_LightmapDecode(Map_FaceAt(m, 0), texel, sizeof texel) == TEXELS)
        *lit = texel[0] == 20 && texel[1] == 30 && texel[2] == 40 && texel[3] == 50;
    Map_Free(m);
    return bits;
}

static uint32_t mark_grey(const char *texture, uint32_t flags)
{ return strcmp(texture, "GREY") == 0 ? flags | MAP_FF_LIQUID | MAP_FF_NOLIGHTMAP : flags; }

/* A face that the hook takes the light from: its lightmap is not even looked for (retail,
 * decomp 124411-124424), so a bad offset does not matter. */
static void face_flags_hook(void)
{
    Map *m;

    build();
    Map_SetFaceFlagsHook(mark_grey);
    m = Map_Load("maps\\lit.vbm");
    CHECK(m != NULL && Map_FaceAt(m, 0)->lightmap == NULL && m->maxLightmapArea == 0u &&
          Map_FaceAt(m, 0)->flags == (MAP_FF_LIQUID | MAP_FF_NOLIGHTMAP), "no light for a marked face");
    if (m != NULL) Map_Free(m);
    i32(LIGHT - 4, 1 << 20);
    m = Map_Load("maps\\lit.vbm");
    CHECK(m != NULL, "nor a complaint about where it should be");
    if (m != NULL) Map_Free(m);
    Map_SetFaceFlagsHook(NULL);
    m = Map_Load("maps\\lit.vbm");
    CHECK(m == NULL, "(any other face with that offset is refused)");
    if (m != NULL) Map_Free(m);
}

int main(void)
{
    Zone *z = Zone_Create("test", 4u << 20);
    int   lit;

    Zone_SetCurrent(z);
    build();
    CHECK(Map_HeaderCheck() == 1, "the check is on by default");
    CHECK(load(&lit) == 0 && warnings == 0 && lit, "a correct map: no report");

    i32(48, LIGHT - 8);
    CHECK(load(&lit) == MAP_HEADER_LIGHTMAP && warnings == 1 && lit,
          "wrong lightMapOffset: reported, light still correct");
    i32(104, 77);
    CHECK(load(&lit) == (MAP_HEADER_LIGHTMAP | MAP_HEADER_COLLDATA) && warnings == 2 && lit,
          "wrong collDataOffset: reported as well");
    i32(48, LIGHT);
    CHECK(load(&lit) == MAP_HEADER_COLLDATA && warnings == 1 && lit, "each field on its own");

    Map_SetHeaderCheck(0);
    i32(48, LIGHT - 8);
    CHECK(load(&lit) == 0 && warnings == 0 && lit, "off, as in retail: silent, same map");
    Map_SetHeaderCheck(1);
    CHECK(load(&lit) != 0, "and on again");

    /* A map without light has nothing to compare lightMapOffset with. */
    build();
    i16(LIGHT - 28, 0);
    i32(48, 12345);
    CHECK(load(&lit) == 0 && warnings == 0, "no lightmaps: lightMapOffset is not judged");

    face_flags_hook();

    Zone_Destroy(z);
    printf("map_header_test: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
