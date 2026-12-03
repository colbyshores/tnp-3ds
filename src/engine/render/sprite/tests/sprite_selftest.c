/*
 * sprite_selftest.c — synthetic, asset-less validation of the sprite lane:
 * `.SFD` parsing (pinned container rules) and the billboard drawer with the
 * per-pixel colormap row. Every draw assertion is EXACT bytes: the camera
 * facing quad at a power-of-two depth makes the projection and the
 * perspective interpolation exactly reproducible in the test with the same
 * float expressions (see sprite/README.md "exactness").
 *
 *   make check        (no arguments, no assets, headless)
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sprite.h"
#include "../fb.h"
#include "../span.h"
#include "../view/view.h"

static int g_fail;
static int g_checks;

#define CHECK(cond, name)                                              \
    do {                                                               \
        g_checks++;                                                    \
        if (!(cond)) {                                                 \
            g_fail++;                                                  \
            printf("FAIL %s\n", (name));                              \
        }                                                              \
    } while (0)

/* ------------------------------------------------------------------ */
/* Guarded framebuffer: drawable 64x48 inside a padded buffer.         */
/* Any write outside the drawable rectangle hits the 0xCD guard and    */
/* fails guards_ok().                                                  */
/* ------------------------------------------------------------------ */

#define FB_W 64
#define FB_H 48
#define FB_STRIDE (FB_W + 8)
#define FB_GUARD_ROWS 2
#define FB_TOTAL ((FB_H + 2 * FB_GUARD_ROWS) * FB_STRIDE)
#define GUARD_BYTE 0xCD
#define CLEAR_IDX 0x10

static uint8_t g_fbMem[FB_TOTAL];
static uint8_t *g_fbPix;

static void fb_setup(Ren_Framebuffer *fb)
{
    memset(g_fbMem, GUARD_BYTE, sizeof(g_fbMem));
    g_fbPix = g_fbMem + (size_t)FB_GUARD_ROWS * FB_STRIDE;
    Ren_FramebufferBind(fb, g_fbPix, FB_STRIDE, FB_W, FB_H);
    Ren_Clear(fb, CLEAR_IDX);
}

static int guards_ok(void)
{
    int y, x;
    for (y = 0; y < FB_H + 2 * FB_GUARD_ROWS; y++)
        for (x = 0; x < FB_STRIDE; x++) {
            int inside = (y >= FB_GUARD_ROWS && y < FB_GUARD_ROWS + FB_H
                          && x < FB_W);
            if (!inside && g_fbMem[(size_t)y * FB_STRIDE + x] != GUARD_BYTE)
                return 0;
        }
    return 1;
}

/* Z buffer with the same guard idea. */
#define ZB_STRIDE FB_W
#define ZB_TOTAL ((FB_H + 2 * FB_GUARD_ROWS) * ZB_STRIDE)
#define ZGUARD 0xABCDu

static uint16_t g_zMem[ZB_TOTAL];
static uint16_t *g_zPix;

static void zb_setup(uint16_t clear)
{
    size_t i;
    for (i = 0; i < ZB_TOTAL; i++)
        g_zMem[i] = ZGUARD;
    g_zPix = g_zMem + (size_t)FB_GUARD_ROWS * ZB_STRIDE;
    for (i = 0; i < (size_t)FB_H * ZB_STRIDE; i++)
        g_zPix[i] = clear;
}

static int zguards_ok(void)
{
    int y, x;
    for (y = 0; y < FB_H + 2 * FB_GUARD_ROWS; y++)
        for (x = 0; x < ZB_STRIDE; x++) {
            int inside = (y >= FB_GUARD_ROWS && y < FB_GUARD_ROWS + FB_H);
            if (!inside && g_zMem[(size_t)y * ZB_STRIDE + x] != ZGUARD)
                return 0;
        }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Synthetic colormap: row 0 identity, row 5 = idx + 0x40,             */
/* row 63 = constant 0x01.                                             */
/* ------------------------------------------------------------------ */

static uint8_t g_cm[SPRITE_COLORMAP_ROWS * SPRITE_COLORMAP_COLS];

static void cm_setup(void)
{
    int r, i;
    for (r = 0; r < (int)SPRITE_COLORMAP_ROWS; r++)
        for (i = 0; i < (int)SPRITE_COLORMAP_COLS; i++)
            g_cm[r * (int)SPRITE_COLORMAP_COLS + i] = (uint8_t)i;
    for (i = 0; i < (int)SPRITE_COLORMAP_COLS; i++)
        g_cm[5 * (int)SPRITE_COLORMAP_COLS + i] = (uint8_t)(i + 0x40);
    for (i = 0; i < (int)SPRITE_COLORMAP_COLS; i++)
        g_cm[63 * (int)SPRITE_COLORMAP_COLS + i] = 0x01;
    Sprite_SetColormap(g_cm);
}

/* ------------------------------------------------------------------ */
/* Test A — .SFD container parse                                       */
/* ------------------------------------------------------------------ */

static void test_sfd_parse(void)
{
    /* DEFAULT.SFD byte dump from formats/sfd.md §4. */
    static const uint8_t def[] = {
        0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x01, 0x00, 0xFC, 0xFF, 0xFD, 0xFF,
        0x00
    };
    Sprite *s;
    SpriteFrame f;

    s = Sprite_LoadSFDBlob(def, sizeof(def));
    CHECK(s != NULL, "A1 default parses");
    if (s) {
        CHECK(Sprite_FrameCount(s) == 1, "A1 count");
        CHECK(Sprite_GetFrame(s, 0, &f), "A1 get");
        CHECK(f.width == 1 && f.height == 1, "A1 dims");
        CHECK(f.originX == -4 && f.originY == -3, "A1 signed origin");
        CHECK(f.pixelBytes == 1 && f.pixels[0] == 0, "A1 pixel");
        Sprite_Free(s);
    }

    /* Two-frame sheet: frame0 2x1 {(1,2)} origin (0,0);
     * frame1 1x3 {(3,4,5)} origin (-1,-2). */
    {
        uint8_t two[33];
        size_t p = 0;
        int32_t v;
#define PUT32(buf, val) do { v = (val); (buf)[p] = (uint8_t)(v & 0xFF); \
    (buf)[p+1] = (uint8_t)((v >> 8) & 0xFF); (buf)[p+2] = (uint8_t)((v >> 16) & 0xFF); \
    (buf)[p+3] = (uint8_t)((v >> 24) & 0xFF); p += 4; } while (0)
#define PUT16(buf, val) do { v = (val); (buf)[p] = (uint8_t)(v & 0xFF); \
    (buf)[p+1] = (uint8_t)((v >> 8) & 0xFF); p += 2; } while (0)
        PUT32(two, 2);          /* frameCount */
        PUT32(two, 12);         /* frameOffset[0] = 4 + 4*2 */
        PUT32(two, 22);         /* frameOffset[1] = 12 + 8 + 2 */
        PUT16(two, 2); PUT16(two, 1); PUT16(two, 0); PUT16(two, 0);
        two[p++] = 1; two[p++] = 2;
        PUT16(two, 1); PUT16(two, 3); PUT16(two, -1); PUT16(two, -2);
        two[p++] = 3; two[p++] = 4; two[p++] = 5;
#undef PUT32
#undef PUT16
        CHECK(p == sizeof(two), "A2 blob built");
        s = Sprite_LoadSFDBlob(two, sizeof(two));
        CHECK(s != NULL, "A2 two-frame parses");
        if (s) {
            Ren_Texture tex;
            CHECK(Sprite_FrameCount(s) == 2, "A2 count");
            CHECK(Sprite_GetFrame(s, 0, &f) && f.width == 2 && f.height == 1
                  && f.pixels[0] == 1 && f.pixels[1] == 2, "A2 frame0");
            CHECK(Sprite_GetFrame(s, 1, &f) && f.width == 1 && f.height == 3
                  && f.originX == -1 && f.originY == -2
                  && f.pixels[0] == 3 && f.pixels[2] == 5, "A2 frame1");
            CHECK(Sprite_GetFrame(s, 2, &f) == 0, "A2 index reject");
            CHECK(Sprite_FrameToTexture(s, 1, &tex)
                  && tex.width == 1 && tex.height == 3 && tex.stride == 1
                  && tex.pixels == f.pixels, "A2 to-texture");
            Sprite_Free(s);
        }
    }

    /* Malformed containers must be rejected with a reason. */
    {
        static const uint8_t zeroCount[] = { 0, 0, 0, 0, 8, 0, 0, 0 };
        static const uint8_t trunc[] = { 2, 0, 0, 0, 8, 0, 0, 0, 9, 0 };
        static const uint8_t badOff0[] = {
            1, 0, 0, 0, 9, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 7
        };
        static const uint8_t gap[] = {
            1, 0, 0, 0, 8, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 7, 0
        };
        static const uint8_t negW[] = {
            1, 0, 0, 0, 8, 0, 0, 0, 0xFF, 0xFF, 1, 0, 0, 0, 0, 0, 7
        };
        static const uint8_t huge[] = {
            1, 0, 0, 0, 8, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0
        };
        CHECK(Sprite_LoadSFDBlob(zeroCount, sizeof(zeroCount)) == NULL
              && Sprite_LastError()[0] != '\0', "A3 count<1 reject");
        CHECK(Sprite_LoadSFDBlob(trunc, sizeof(trunc)) == NULL, "A3 trunc reject");
        CHECK(Sprite_LoadSFDBlob(badOff0, sizeof(badOff0)) == NULL, "A3 off0 reject");
        CHECK(Sprite_LoadSFDBlob(gap, sizeof(gap)) == NULL, "A3 gap/EOF reject");
        CHECK(Sprite_LoadSFDBlob(negW, sizeof(negW)) == NULL, "A3 neg dim reject");
        CHECK(Sprite_LoadSFDBlob(huge, sizeof(huge)) == NULL, "A3 huge reject");
        CHECK(Sprite_LoadSFDBlob(NULL, 100) == NULL, "A3 null blob reject");
        CHECK(Sprite_GetFrame(NULL, 0, &f) == 0, "A4 null handle reject");
        Sprite_Free(NULL); /* must not crash */
    }
}

/* ------------------------------------------------------------------ */
/* Test B — camera-facing exact rectangle + per-pixel colormap         */
/* ------------------------------------------------------------------ */

/* 8x8 column-gradient frame: texel(r,c) = c+1 (never transparent). */
static uint8_t g_grad[64];

static void grad_setup(void)
{
    int r, c;
    for (r = 0; r < 8; r++)
        for (c = 0; c < 8; c++)
            g_grad[r * 8 + c] = (uint8_t)(c + 1);
}

/*
 * The exact expected rectangle for a square frame of world size 2*half at
 * (depth,0,0) in front of the identity camera, computed with the SAME float
 * expressions the drawer uses (project.h convention, sprite.c):
 *   sx = centreX + xScale*aspect*(rx/w), sy = centreY - yScale*(ry/w)
 * with w = depth (power of two -> every interpolation step is exact).
 */
typedef struct { float sxL, sxR, syT, syB; int x0, x1, y0, y1; } Rect;

static void expected_rect(const Ren_View *v, float depth, float half,
                          Rect *r)
{
    float rw = 1.0f / depth;
    r->sxR = v->centreX + v->xScale * v->aspect * (half * rw);
    r->sxL = v->centreX + v->xScale * v->aspect * (-half * rw);
    r->syT = v->centreY - v->yScale * (half * rw);
    r->syB = v->centreY - v->yScale * (-half * rw);
    r->x0 = (int)ceilf(r->sxL - 0.5f);
    r->x1 = (int)floorf(r->sxR - 0.5f);
    r->y0 = (int)ceilf(r->syT - 0.5f);
    r->y1 = (int)floorf(r->syB - 0.5f);
}

static void test_camera_exact(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    Rect r;
    int wrote, x, y, bad = 0;

    fb_setup(&fb);
    cm_setup();
    grad_setup();

    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    Ren_TextureInit(&tex, g_grad, 8, 8, 8);
    Ren_DrawStateInit(&ds, &fb);

    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 5, &v);
    expected_rect(&v, 16.0f, 4.0f, &r);

    CHECK(r.x0 == 24 && r.x1 == 39 && r.y0 == 18 && r.y1 == 29,
          "B exact rectangle 24..39 x 18..29");
    CHECK(wrote == 192, "B wrote 192");

    for (y = 0; y < FB_H; y++)
        for (x = 0; x < FB_W; x++) {
            uint8_t want = CLEAR_IDX;
            uint8_t got = fb.pixels[(size_t)y * fb.stride + x];
            if (x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1) {
                int tu = (int)(((float)x + 0.5f - r.sxL)
                               / (r.sxR - r.sxL) * 8.0f);
                want = (uint8_t)(0x40 + tu + 1); /* colormap row 5 */
            }
            if (got != want) {
                if (bad < 4)
                    printf("  B pixel (%d,%d) got %02X want %02X\n",
                           x, y, got, want);
                bad++;
            }
        }
    CHECK(bad == 0, "B exact bytes incl colormap row 5");
    CHECK(guards_ok(), "B guards intact");

    /* Row 0 is the identity row: bytes equal the raw texels. */
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    bad = 0;
    for (y = r.y0; y <= r.y1; y++)
        for (x = r.x0; x <= r.x1; x++) {
            int tu = (int)(((float)x + 0.5f - r.sxL)
                           / (r.sxR - r.sxL) * 8.0f);
            if (fb.pixels[(size_t)y * fb.stride + x] != (uint8_t)(tu + 1))
                bad++;
        }
    CHECK(bad == 0 && wrote == 192, "B identity row 0");

    /* No colormap installed: raw texels. */
    fb_setup(&fb);
    Sprite_SetColormap(NULL);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 5, &v);
    bad = 0;
    for (y = r.y0; y <= r.y1; y++)
        for (x = r.x0; x <= r.x1; x++) {
            int tu = (int)(((float)x + 0.5f - r.sxL)
                           / (r.sxR - r.sxL) * 8.0f);
            if (fb.pixels[(size_t)y * fb.stride + x] != (uint8_t)(tu + 1))
                bad++;
        }
    CHECK(bad == 0 && wrote == 192, "B raw fallback with no colormap");
    Sprite_SetColormap(g_cm);

    /* colormapRow above the last row clamps to row 63 (constant 0x01). */
    fb_setup(&fb);
    {
        static uint8_t solid[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
        Ren_Texture st;
        Ren_TextureInit(&st, solid, 2, 2, 2);
        wrote = Sprite_DrawQuad(&ds, &st, Ren_V3(16.0f, 0.0f, 0.0f), 8.0f,
                                SPRITE_TYPE_CAMERA, 200, &v);
        CHECK(wrote == 192, "H clamp row wrote");
        bad = 0;
        for (y = r.y0; y <= r.y1; y++)
            for (x = r.x0; x <= r.x1; x++)
                if (fb.pixels[(size_t)y * fb.stride + x] != 0x01)
                    bad++;
        CHECK(bad == 0, "H row clamps to 63");
    }
}

/* ------------------------------------------------------------------ */
/* Test C — transparency: index 0 writes neither colour nor Z          */
/* ------------------------------------------------------------------ */

static void test_transparency(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    uint8_t frame[16];
    int r, c, wrote, bad = 0;

    fb_setup(&fb);
    cm_setup();

    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++)
            frame[r * 4 + c] = ((r + c) & 1) ? 7 : 0; /* checkerboard */
    Ren_TextureInit(&tex, frame, 4, 4, 4);
    Ren_DrawStateInit(&ds, &fb);

    /* size 4 square frame at depth 16 -> rect x 28..35, y 21..26.
     * Pixel-centre sampling of a quad spanning [28,36]x[21,27] with 4x4
     * texels: tu = floor(4*(x+0.5-28)/8), tv = floor(4*(y+0.5-21)/6)
     * (all dyadic -> exact). 8x6 px, half transparent -> 24 writes. */
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16.0f, 0.0f, 0.0f), 4.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 24, "C half the texels transparent");
    for (r = 0; r < 6; r++)
        for (c = 0; c < 8; c++) {
            int x = 28 + c, y = 21 + r;
            int tu = (int)(4.0f * ((float)c + 0.5f) / 8.0f);
            int tv = (int)(4.0f * ((float)r + 0.5f) / 6.0f);
            uint8_t got = fb.pixels[(size_t)y * fb.stride + x];
            uint8_t want = ((tv + tu) & 1) ? 7 : CLEAR_IDX;
            if (got != want) bad++;
        }
    CHECK(bad == 0, "C transparent pixels keep background");
    CHECK(guards_ok(), "C guards intact");
}

/* ------------------------------------------------------------------ */
/* Test D — Z test: nearer occludes, strict less, guards                 */
/* ------------------------------------------------------------------ */

static void test_ztest(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture texA, texB;
    static uint8_t solidA[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
    static uint8_t solidB[4] = { 0x55, 0x55, 0x55, 0x55 };
    int wrote, x, y, bad = 0;

    fb_setup(&fb);
    zb_setup(0xFFFFu);
    cm_setup();

    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);

    Ren_TextureInit(&texA, solidA, 2, 2, 2);
    Ren_TextureInit(&texB, solidB, 2, 2, 2);
    Ren_DrawStateInit(&ds, &fb);
    ds.zbuf = g_zPix;
    ds.zstride = ZB_STRIDE;
    ds.zTest = 1;
    ds.zWrite = 1;

    /* Far sprite at depth 16: rect half = 4 -> 24..39 x 18..29, z = 16. */
    wrote = Sprite_DrawQuad(&ds, &texA, Ren_V3(16.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 192, "D far sprite drawn");

    /* Near sprite at depth 8 overwrites it (8 < 16). Its rect is
     * 16..47 x 12..35 (768 px), z = 8. */
    wrote = Sprite_DrawQuad(&ds, &texB, Ren_V3(8.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 768, "D near sprite overwrites");

    /* Farther sprite at depth 32 (rect 28..35 x 21..26, inside the near
     * one) is rejected everywhere (32 < 8 false). */
    wrote = Sprite_DrawQuad(&ds, &texA, Ren_V3(32.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "D farther sprite rejected (strict <)");

    for (y = 12; y <= 35; y++)
        for (x = 16; x <= 47; x++) {
            if (fb.pixels[(size_t)y * fb.stride + x] != 0x55) bad++;
            if (g_zPix[(size_t)y * ZB_STRIDE + x] != 8) bad++;
        }
    CHECK(bad == 0, "D near bytes + zbuf store");
    CHECK(fb.pixels[0] == CLEAR_IDX, "D outside untouched");
    CHECK(zguards_ok(), "D zbuf guards intact");
    CHECK(guards_ok(), "D fb guards intact");

    /* zTest off: the same far sprite now draws over the near one. Its rect
     * at depth 32 is x 28..35, y 21..26 (48 px). */
    ds.zTest = 0;
    wrote = Sprite_DrawQuad(&ds, &texA, Ren_V3(32.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 48 && fb.pixels[21 * fb.stride + 28] == 0x2A,
          "D zTest=0 draws regardless");
}

/* ------------------------------------------------------------------ */
/* Test E — clipping: straddling, fully offscreen, behind camera        */
/* ------------------------------------------------------------------ */

static void test_clipping(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    static uint8_t solid[4] = { 0x33, 0x33, 0x33, 0x33 };
    int wrote, x, y, touched = 0;

    fb_setup(&fb);
    cm_setup();
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);
    Ren_TextureInit(&tex, solid, 2, 2, 2);
    Ren_DrawStateInit(&ds, &fb);

    /* Centre at y=16 puts the rect at x in [-8, 8]: columns 0..7 visible,
     * rows 18..29 (same depth/size as test B). */
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16.0f, 16.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 8 * 12, "E straddling clipped to 8x12");
    for (y = 0; y < FB_H; y++)
        for (x = 8; x < FB_W; x++)
            if (fb.pixels[(size_t)y * fb.stride + x] != CLEAR_IDX)
                touched++;
    CHECK(touched == 0, "E nothing drawn right of clip");
    CHECK(guards_ok(), "E guards intact");

    /* Fully offscreen left. */
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16.0f, 64.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "E offscreen writes nothing");

    /* Behind the camera. */
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(-16.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 0, "E behind camera writes nothing");

    /* Extreme magnification: depth 2, half-extent 4 -> the quad covers the
     * whole screen; every write must stay inside the clip rect. */
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(2.0f, 0.0f, 0.0f), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == FB_W * FB_H, "E huge quad clipped to full screen");
    CHECK(guards_ok(), "E huge-clip guards intact");

    /* Degenerate inputs. */
    CHECK(Sprite_DrawQuad(NULL, &tex, Ren_V3(0, 0, 0), 1, 4, 0, &v) == -1,
          "E null ds -> -1");
    CHECK(Sprite_DrawQuad(&ds, NULL, Ren_V3(0, 0, 0), 1, 4, 0, &v) == -1,
          "E null frame -> -1");
    CHECK(Sprite_DrawQuad(&ds, &tex, Ren_V3(0, 0, 0), 0.0f, 4, 0, &v) == 0,
          "E zero size -> 0");
    CHECK(Sprite_DrawQuad(&ds, &tex, Ren_V3(0, 0, 0), INFINITY, 4, 0, &v) == 0,
          "E non-finite size -> 0");
}

/* ------------------------------------------------------------------ */
/* Test F — spritetype variants                                        */
/* ------------------------------------------------------------------ */

static void snapshot_fb(const Ren_Framebuffer *fb, uint8_t *out)
{
    int y;
    for (y = 0; y < FB_H; y++)
        memcpy(out + (size_t)y * FB_W, fb->pixels + (size_t)y * fb->stride,
               (size_t)FB_W);
}

static void test_spritetypes(void)
{
    Ren_Framebuffer fb;
    Ren_DrawState ds;
    Ren_View v;
    Ren_Camera cam;
    Ren_Texture tex;
    static uint8_t solid[4] = { 0x2A, 0x2A, 0x2A, 0x2A };
    static uint8_t snapCam[FB_H * FB_W];
    static uint8_t snapVert[FB_H * FB_W];
    static uint8_t snapVertRoll[FB_H * FB_W];
    int wrote;

    cm_setup();
    Ren_TextureInit(&tex, solid, 2, 2, 2);

    /* CAMERA vs VERTICAL vs FULL vs VECTOR at yaw=pitch=roll=0: all four
     * produce the identical upright view-aligned quad (FULL/VECTOR are the
     * documented camera-facing fallback). */
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);
    Ren_DrawStateInit(&ds, &fb);

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f,
                            SPRITE_TYPE_CAMERA, 0, &v);
    CHECK(wrote == 192, "F camera draws");
    snapshot_fb(&fb, snapCam);

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f,
                            SPRITE_TYPE_VERTICAL, 0, &v);
    snapshot_fb(&fb, snapVert);
    CHECK(wrote == 192 && memcmp(snapCam, snapVert, sizeof(snapCam)) == 0,
          "F vertical == camera at zero pose");

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f,
                            SPRITE_TYPE_FULL, 0, &v);
    CHECK(wrote == 192 && memcmp(snapCam, snapVert, sizeof(snapCam)) == 0,
          "F full falls back to camera (documented)");

    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f,
                            SPRITE_TYPE_VECTOR, 0, &v);
    CHECK(wrote == 192, "F vector falls back");

    /* VERTICAL is roll-invariant: rolling the camera 90 deg must not move
     * an upright billboard. */
    cam.roll = 1.5707963f;
    View_Setup(&v, FB_W, FB_H);
    View_SetCamera(&v, &cam, 1.5707963f);
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f,
                            SPRITE_TYPE_VERTICAL, 0, &v);
    snapshot_fb(&fb, snapVertRoll);
    CHECK(wrote == 192 && memcmp(snapVert, snapVertRoll, sizeof(snapVert)) == 0,
          "F vertical is roll-invariant");

    /* FLOOR: a flat quad seen from a pitched-down camera draws something
     * inside the clip rect (orientation math is a port decision — the
     * assertion is containment, not exact bytes). */
    {
        int x, y, any = 0;
        cam.roll = 0.0f;
        cam.origin = Ren_V3(0.0f, 0.0f, 10.0f);
        cam.pitch = -0.7853982f; /* -45 deg, looking down */
        View_Setup(&v, FB_W, FB_H);
        View_SetCamera(&v, &cam, 1.5707963f);
        fb_setup(&fb);
        wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(8.0f, 0.0f, 0.0f), 8.0f,
                                SPRITE_TYPE_FLOOR, 0, &v);
        for (y = 0; y < FB_H; y++)
            for (x = 0; x < FB_W; x++)
                if (fb.pixels[(size_t)y * fb.stride + x] != CLEAR_IDX)
                    any++;
        CHECK(wrote > 0 && wrote == any, "F floor projects a visible quad");
        CHECK(guards_ok(), "F floor guards intact");
    }

    /* Out-of-range spritetype draws nothing. */
    View_Setup(&v, FB_W, FB_H);
    memset(&cam, 0, sizeof(cam));
    View_SetCamera(&v, &cam, 1.5707963f);
    fb_setup(&fb);
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f, 5, 0, &v);
    CHECK(wrote == 0, "F spritetype 5 rejected");
    wrote = Sprite_DrawQuad(&ds, &tex, Ren_V3(16, 0, 0), 8.0f, -1, 0, &v);
    CHECK(wrote == 0, "F spritetype -1 rejected");
    CHECK(guards_ok(), "F guards intact");
}

int main(void)
{
    test_sfd_parse();
    test_camera_exact();
    test_transparency();
    test_ztest();
    test_clipping();
    test_spritetypes();

    printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
