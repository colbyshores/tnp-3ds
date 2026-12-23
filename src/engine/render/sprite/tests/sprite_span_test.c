/*
 * sprite_span_test.c - spr_draw_span's shortcuts against the definition.
 *
 * Provenance: original.
 *
 * Draws random rows with the scanline filler and again pixel by pixel through spr_sample, and
 * compares colour, depth and count. The rows are the shapes the filler treats differently: at
 * one depth or not, magnified until a texel covers many pixels, axis-aligned with a texture
 * coordinate resting on a whole number, partly outside the texture, nearer than the depth
 * scale reaches. Includes sprite.c, whose filler is static.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pal.h"

/* The sheets of the cache test come from here, not from a pack. */
#define Resource_LoadFile fake_LoadFile
#define Resource_Free     fake_Free
#include "../sprite.c"

static int fake_loads, fake_room = 99;      /* sheets that fit in memory at a time */
static int fake_held;
resource_result fake_LoadFile(const char *name, void **out, size_t *len)
{
    static const uint8_t sheet[] = { 1, 0, 0, 0, 8, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 5 };

    fake_loads++;
    if (strcmp(name, "none") == 0)
        return RESOURCE_ERR_NOTFOUND;
    if (fake_held >= fake_room)
        return RESOURCE_ERR_MEMORY;
    fake_held++;
    *len = sizeof sheet;
    *out = PAL_Mem_Alloc(sizeof sheet);
    memcpy(*out, sheet, sizeof sheet);
    return RESOURCE_OK;
}
void fake_Free(void *p) { fake_held--; PAL_Mem_Free(p); }

static int memory_test(void)
{
    const Sprite *s;
    int           i, bad = 0;
#define WANT(cond) do { if (!(cond)) { bad++; printf("FAIL: %s\n", #cond); } } while (0)

    fake_room = 2;
    WANT(Sprite_Preload(1, "a") == 1 && Sprite_Preload(2, "b") == 1);
    WANT(Sprite_Preload(3, "c") == 0 && fake_held == 2);           /* ahead of time: no pushing */
    WANT(Sprite_Cached(1, &s) && s != NULL && Sprite_Cached(2, &s) && s != NULL);
    fake_loads = 0;
    WANT(Sprite_Acquire(3, "c") == NULL && fake_loads == 0);       /* not in every frame */
    for (i = 0; i < 5000; i++) (void)Sprite_Cached(3, &s);
    WANT(Sprite_Acquire(3, "c") != NULL && fake_held == 2);        /* later: an old one goes */
    WANT(Sprite_Cached(1, &s) == 0);
    fake_loads = 0;
    WANT(Sprite_Acquire(4, "none") == NULL && Sprite_Acquire(4, "none") == NULL && fake_loads == 1);
    Sprite_FlushCache();
    WANT(fake_held == 0);
    return bad;
}

#define W 640

static uint8_t  g_tex[256 * 256], g_cm[64 * 256], g_trans[65536], g_tint[256];
static uint8_t  g_row[W], g_want[W];
static uint16_t g_z[W], g_zwant[W];

static float rnd(float lo, float hi) { return lo + (hi - lo) * (float)rand() / (float)RAND_MAX; }

static int reference(const Ren_DrawState *ds, int x0, int x1, const SprSVert *L,
                     const SprSVert *R, const Ren_Texture *tex, const SprPaint *p)
{
    int x, wrote = 0;

    for (x = x0; x <= x1; x++) {
        int      tu, tv;
        uint16_t z;
        uint8_t  t, c;
        if (!spr_sample(L, R, R->x - L->x, x, tex, &tu, &tv, &z))
            continue;
        t = tex->pixels[tv * tex->stride + tu];
        if (t == SPRITE_TRANS_INDEX || (ds->zTest && z > g_zwant[x]))
            continue;
        c = g_cm[p->row * 256 + (p->tint != NULL ? p->tint[t] : t)];
        if (p->blend == SPRITE_BLEND_OVER)   c = p->trans[c * 256 + g_want[x]];
        if (p->blend == SPRITE_BLEND_UNDER)  c = p->trans[g_want[x] * 256 + c];
        if (p->blend == SPRITE_BLEND_SHADOW) c = p->trans[256 + g_want[x]];
        g_want[x] = c;
        if (ds->zWrite && p->blend == SPRITE_BLEND_NONE)
            g_zwant[x] = z;
        wrote++;
    }
    return wrote;
}

int main(void)
{
    static const int size[] = { 1, 3, 8, 35, 64, 128, 255, 256 };
    Ren_Framebuffer fb;
    Ren_DrawState   ds;
    long            i, flat = 0, pixels = 0;

    for (i = 0; i < (long)sizeof g_tex; i++) g_tex[i] = (uint8_t)(rand() % 5 ? rand() : SPRITE_TRANS_INDEX);
    for (i = 0; i < (long)sizeof g_cm; i++) g_cm[i] = (uint8_t)rand();
    for (i = 0; i < (long)sizeof g_trans; i++) g_trans[i] = (uint8_t)rand();
    for (i = 0; i < 256; i++) g_tint[i] = (uint8_t)rand();
    Sprite_SetColormap(g_cm);
    Ren_FramebufferBind(&fb, g_row, W, W, 1);
    Ren_DrawStateInit(&ds, &fb);
    ds.zbuf = g_z;
    ds.zstride = W;

    for (i = 0; i < 200000; i++) {
        Ren_Texture tex;
        SprSVert    L, R;
        SprPaint    p;
        SprFlat     f;
        int         x, x0, x1, got, want, k;
        float       u[2], v[2];
        const int   tw = size[rand() % 8], th = size[rand() % 8];

        Ren_TextureInit(&tex, g_tex, tw, th, tw);
        L.x = rnd(-4.0f, 600.0f);
        R.x = L.x + rnd(0.0f, rand() % 2 ? 60.0f : 639.0f);
        L.r = 1.0f / (rand() % 4 ? rnd(30.0f, 900.0f) : rnd(0.5f, 30.0f));
        if (rand() % 6 == 0) L.r = rnd(0.06f, 0.9f);       /* nearer than the depth scale goes */
        k = rand() % 4;
        R.r = k == 0 ? L.r : k == 1 ? L.r * rnd(0.999997f, 1.000003f) :
              k == 2 ? L.r * rnd(0.9999f, 1.0001f) : L.r * rnd(0.4f, 2.5f);
        for (k = 0; k < 2; k++) {
            u[k] = rnd(0.0f, (float)tw);
            v[k] = rnd(0.0f, (float)th);
        }
        if (rand() % 2) u[1] = u[0];                       /* across the view: one is constant */
        else if (rand() % 2) v[1] = v[0];
        if (rand() % 4 == 0) { u[0] = 0.0f; u[1] = (float)tw; }
        if (rand() % 8 == 0) v[0] = v[1] = (float)(rand() % (th + 1));
        if (rand() % 8 == 0) u[1] += 0.4f;
        L.y = R.y = 0.0f;
        L.au = u[0] * L.r; L.av = v[0] * L.r;
        R.au = u[1] * R.r; R.av = v[1] * R.r;
        x0 = (int)ceilf(L.x); x1 = (int)ceilf(R.x) - 1;
        if (x0 < 0) x0 = 0;
        if (x1 > W - 1) x1 = W - 1;
        if (x0 > x1)
            continue;
        p.row = rand() % 64;
        p.blend = rand() % 4;
        p.trans = g_trans;
        p.tint = rand() % 2 ? g_tint : NULL;
        ds.zTest = rand() % 2;
        ds.zWrite = rand() % 2;
        for (x = 0; x < W; x++) {
            g_row[x] = g_want[x] = (uint8_t)rand();
            g_z[x] = g_zwant[x] = (uint16_t)(rand() % 3 ? 65535 - 1311360.0f * L.r : rand());
        }
        flat += spr_flat(&f, &L, &R, R.x - L.x, x0, x1, &tex);
        got = spr_draw_span(&ds, 0, x0, x1, &L, &R, &tex, &p);
        want = reference(&ds, x0, x1, &L, &R, &tex, &p);
        pixels += x1 - x0 + 1;
        if (got != want || memcmp(g_row, g_want, W) || memcmp(g_z, g_zwant, sizeof g_z)) {
            printf("FAIL row %ld: %d/%d pixels, tex %dx%d, x %.3f..%.3f, r %.9g %.9g, "
                   "u %.6f..%.6f v %.6f..%.6f blend %d\n", i, got, want, tw, th, L.x, R.x, L.r,
                   R.r, u[0], u[1], v[0], v[1], p.blend);
            return 1;
        }
    }
    printf("sprite_span_test: 200000 rows, %ld pixels as defined, %ld rows at one depth\n",
           pixels, flat);
    if (memory_test() != 0)
        return 1;
    printf("sprite_span_test: sheets without memory are tried again\n");
    return flat > 20000 ? 0 : 1;
}
